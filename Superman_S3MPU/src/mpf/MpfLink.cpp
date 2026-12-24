/**************************************************************************
    MpfLink.cpp - the LISY protocol, board side (see MpfLink.h).

    Written against MPF's mpf/platforms/lisy (0.57.6 and the dev branch).
    A command is one byte plus a payload whose length depends on the
    command. There is no framing, so an unknown command means the stream
    can't be trusted any more: the coils go off until MPF resets the link.
 **************************************************************************/
#include "MpfLink.h"
#include "../machine/Machine.h"
#include "../audio/Audio.h"
#include "../console/Console.h"

namespace mpf {

enum Cmd : uint8_t {
  kGetHardware = 0, kGetVersion = 1, kGetApiVersion = 2, kGetLampCount = 3,
  kGetCoilCount = 4, kGetSoundCount = 5, kGetDisplayCount = 6,
  kGetDisplayInfo = 7, kGetGameInfo = 8, kGetSwitchCount = 9,
  kGetLamp = 10, kLampOn = 11, kLampOff = 12, kFadeLights = 13, kGetLightCount = 19,
  kGetCoil = 20, kCoilOn = 21, kCoilOff = 22, kCoilPulse = 23,
  kSetPulseTime = 24, kSetRecycleTime = 25,
  kDisplay0 = 30, kDisplay6 = 36,
  kGetSwitch = 40, kGetChangedSwitch = 41,
  kPlaySound = 50, kStopSounds = 51, kPlayFile = 52, kSpeak = 53, kSetVolume = 54,
  kSetRule = 60, kReset = 100, kWatchdog = 101,
};

constexpr uint8_t kNumSwitches = 65;         // 64 + the TEST button
constexpr uint8_t kTestSwitch = 64;
constexpr uint8_t kFirstCoil = 4, kLastCoil = 15;
constexpr uint8_t kFirstAux = 16, kNumAux = 7;
constexpr uint8_t kNumCoils = kFirstAux + kNumAux;
constexpr uint8_t kLampCoil = 100;           // coil 100 + n = lamp n
constexpr uint8_t kNumDisplays = 5;
constexpr uint8_t kDisplayTypeAscii = 5;     // not BCD: MPF sends a blank as "0" there
constexpr uint8_t kDefaultPulseMs = 20;
constexpr uint32_t kPartialTimeoutMs = 200;  // half a command, then silence: MPF was stopped
constexpr uint8_t kMaxTrips = 3;             // overcurrent re-arms before giving up
constexpr uint32_t kTripForgetMs = 60000;

enum State : uint8_t {
  kWaiting,       // no MPF session (or reset, before its first watchdog)
  kLive,          // MPF in charge, coils armed
  kLost,          // watchdog late: outputs off, session kept
  kFault,         // unknown command: outputs off until MPF resets the link
};

static Stream *gPort = nullptr;
static SoundFn gPlaySound = nullptr;
static uint8_t gSoundCount = 0;
static State gState = kWaiting;
static uint32_t gLastWatchdog = 0;
static uint32_t gNow = 0;

// receiver
static uint8_t gBuf[264];                    // command + payload
static uint16_t gLen = 0;
static uint32_t gLastByte = 0;

// outputs MPF asked for
static uint8_t gAuxWant = 0;
static uint8_t gAuxTimed = 0;                // outputs that are only pulsed
static uint32_t gAuxOffAt[kNumAux];
static uint64_t gLampTimed = 0;
static uint32_t gLampOffAt[64];
static uint8_t gPulseMs[kNumCoils];
static uint8_t gLampPulseMs[64];
static uint8_t gRecycleMs[kNumCoils];

// hardware rules: two copies, so the I/O task never sees one half changed
static machine::AutoFire gRules[2][kLastCoil - kFirstCoil + 1];
static uint8_t gRuleSet = 0, gNumRules = 0;

static uint8_t gReported[(kNumSwitches + 7) / 8];   // switch states MPF knows
static bool gLoop[audio::kNumVoices];
static char gLoopPath[audio::kNumVoices][48];

static uint8_t gTrips = 0;
static uint32_t gLastTrip = 0;
static bool gGaveUp = false;
static uint32_t gCommands = 0, gTimeouts = 0;
static uint16_t gWarnedHold = 0, gWarnedRule = 0;   // one message per coil

// ---------------------------------------------------------------- outputs
static bool isCoil(uint8_t n) { return n >= kFirstCoil && n <= kLastCoil; }
static bool isAux(uint8_t n) { return n >= kFirstAux && n < kNumCoils; }
static bool isLampCoil(uint8_t n) { return n >= kLampCoil && n < kLampCoil + machine::kNumLamps; }

static void applyAux() {
  for (uint8_t i = 0; i < kNumAux; i++) machine::setAux(i, gState == kLive && ((gAuxWant >> i) & 1));
}

static void outputsOff() {
  machine::disableCoils();                   // drops the queue, disarms the I/O board
  applyAux();                                // gState is no longer kLive
}

static void setAux(uint8_t i, bool on, uint8_t pulseMs = 0) {
  uint8_t bit = (uint8_t)(1 << i);
  if (on) gAuxWant |= bit;
  else gAuxWant &= (uint8_t)~bit;
  if (on && pulseMs) {
    gAuxTimed |= bit;
    gAuxOffAt[i] = gNow + pulseMs;
  } else {
    gAuxTimed &= (uint8_t)~bit;
  }
  applyAux();
}

static void setLamp(uint8_t n, bool on, uint8_t pulseMs = 0) {
  if (n >= machine::kNumLamps) return;
  machine::setLamp(n, on);
  if (on && pulseMs) {
    gLampTimed |= 1ULL << n;
    gLampOffAt[n] = gNow + pulseMs;
  } else {
    gLampTimed &= ~(1ULL << n);
  }
}

static void endTimedOutputs() {
  for (uint8_t i = 0; i < kNumAux; i++) {
    if ((gAuxTimed & (1 << i)) && (int32_t)(gNow - gAuxOffAt[i]) >= 0) setAux(i, false);
  }
  if (!gLampTimed) return;
  for (uint8_t n = 0; n < machine::kNumLamps; n++) {
    if (((gLampTimed >> n) & 1) && (int32_t)(gNow - gLampOffAt[n]) >= 0) setLamp(n, false);
  }
}

static void pulse(uint8_t n) {
  if (isCoil(n)) {
    if (gState == kLive && gPulseMs[n]) machine::pulseCoil(n, gPulseMs[n]);
  } else if (isAux(n)) {
    if (gPulseMs[n]) setAux(n - kFirstAux, true, gPulseMs[n]);
  } else if (isLampCoil(n)) {
    if (gLampPulseMs[n - kLampCoil]) setLamp(n - kLampCoil, true, gLampPulseMs[n - kLampCoil]);
  }
}

static void coilOn(uint8_t n) {
  if (isAux(n)) setAux(n - kFirstAux, true);
  else if (isLampCoil(n)) setLamp(n - kLampCoil, true);
  else if (isCoil(n)) {
    // the I/O board's decoder drives one coil at a time: holding one would
    // block all the others, and these coils aren't made for it
    if (!(gWarnedHold & (1 << n))) console::eventf("MPF: coil %u can't be held on, pulsed instead", n);
    gWarnedHold |= (uint16_t)(1 << n);
    pulse(n);
  }
}

static void coilOff(uint8_t n) {
  if (isAux(n)) setAux(n - kFirstAux, false);
  else if (isLampCoil(n)) setLamp(n - kLampCoil, false);
  // decoded coils: a pulse ends by itself
}

// ---------------------------------------------------------------- rules
// coil, switch 1-3 (0x80 = inverted), pulse ms, pulse power, hold power,
// flags 1-3 (bit 0 = pulse on hit, bit 1 = off on release)
static void setRule(const uint8_t *p) {
  uint8_t coil = p[0], sw = p[1], ms = p[4], flags = p[7];
  const machine::AutoFire *old = gRules[gRuleSet];
  machine::AutoFire *next = gRules[gRuleSet ^ 1];
  uint8_t n = 0;
  for (uint8_t i = 0; i < gNumRules; i++) if (old[i].coil != coil) next[n++] = old[i];
  if (flags & 1) {
    if (isCoil(coil) && sw < machine::kNumSwitches && ms) {
      if ((flags & 2) && !(gWarnedRule & (1 << coil))) {
        gWarnedRule |= (uint16_t)(1 << coil);
        console::eventf("MPF: coil %u: full pulse, release and hold not supported", coil);
      }
      next[n++] = { sw, coil, ms, gRecycleMs[coil] };
    } else {
      console::eventf("MPF: rule for coil %u, switch %u not possible (coils 4-15, NO switches 0-63)", coil, sw & 0x7F);
    }
  }
  gRuleSet ^= 1;
  gNumRules = n;
  machine::setAutoFire(next, n, n);
}

static void clearRules() {
  gNumRules = 0;
  machine::setAutoFire(gRules[gRuleSet], 0, 0);
}

// ---------------------------------------------------------------- switches
static bool closedNow(uint8_t n) { return n == kTestSwitch ? machine::testButtonHeld() : machine::switchClosed(n); }
static bool exists(uint8_t n) { return n == kTestSwitch || (n < machine::kNumSwitches && (n & 7) < 6); }
static bool reported(uint8_t n) { return (gReported[n >> 3] >> (n & 7)) & 1; }
static void setReported(uint8_t n, bool closed) {
  if (closed) gReported[n >> 3] |= (uint8_t)(1 << (n & 7));
  else gReported[n >> 3] &= (uint8_t)~(1 << (n & 7));
}

// Next change MPF hasn't been told: number | 0x80 when closed, 127 = none.
// The event queue keeps short closures (spinners); comparing against the
// present state afterwards repairs anything the queue missed.
static uint8_t nextChange() {
  uint8_t ev;
  while ((ev = machine::nextSwitch()) != machine::kNoSwitch) {
    bool closed = !(ev & machine::kSwitchOpened);
    uint8_t n = ev & 0x7F;
    if (n == machine::kTestButton) n = kTestSwitch;
    if (!exists(n) || reported(n) == closed) continue;
    setReported(n, closed);
    return (uint8_t)(n | (closed ? 0x80 : 0));
  }
  for (uint8_t n = 0; n < kNumSwitches; n++) {
    if (!exists(n)) continue;
    bool closed = closedNow(n);
    if (reported(n) == closed) continue;
    setReported(n, closed);
    return (uint8_t)(n | (closed ? 0x80 : 0));
  }
  return 127;
}

// ---------------------------------------------------------------- displays
static void showText(uint8_t display, const uint8_t *text, uint8_t len) {
  if (display >= kNumDisplays) return;
  for (uint8_t d = 0; d < machine::kDigits; d++) {
    uint8_t c = d < len ? text[d] : ' ';
    machine::setDigit(display + 1, d, (c >= '0' && c <= '9') ? c - '0' : 0x0F);
  }
}

// ---------------------------------------------------------------- sound
// track 1 = original sounds and the "effect" SD voice, track 2 = "music"
static bool voiceOf(uint8_t track, audio::Voice &v) {
  if (track != 1 && track != 2) return false;
  v = track == 2 ? audio::kMusic : audio::kEffect;
  return true;
}

static void playFile(uint8_t track, uint8_t flags, const char *name) {
  audio::Voice v;
  if (!voiceOf(track, v) || !*name) return;
  snprintf(gLoopPath[v], sizeof(gLoopPath[v]), "%s%s", *name == '/' ? "" : "/", name);
  gLoop[v] = flags & 1;
  audio::play(v, gLoopPath[v]);
}

static void stopSounds(uint8_t track) {
  audio::Voice v;
  if (!voiceOf(track, v)) return;
  gLoop[v] = false;
  audio::stop(v);
  if (track == 1) machine::stopSound();
}

static void repeatLoops() {
  for (uint8_t v = 0; v < audio::kNumVoices; v++) {
    if (!gLoop[v]) continue;
    audio::VoiceState s = audio::state((audio::Voice)v);
    if (s == audio::kFailed) gLoop[v] = false;
    else if (s == audio::kIdle) audio::play((audio::Voice)v, gLoopPath[v]);
  }
}

// ---------------------------------------------------------------- session
static void resetSession() {
  gState = kWaiting;
  gAuxWant = gAuxTimed = 0;
  outputsOff();
  clearRules();
  for (uint8_t i = 0; i < kNumCoils; i++) {
    gPulseMs[i] = kDefaultPulseMs;
    gRecycleMs[i] = 0;
  }
  for (uint8_t i = 0; i < machine::kNumLamps; i++) gLampPulseMs[i] = kDefaultPulseMs;
  gLampTimed = 0;
  machine::allLampsOff();
  machine::blankAllDisplays();
  stopSounds(1);
  stopSounds(2);
  machine::clearSwitchEvents();
  for (uint8_t n = 0; n < kNumSwitches; n++) setReported(n, exists(n) && closedNow(n));
  gTrips = 0;
  gGaveUp = false;
  gWarnedHold = gWarnedRule = 0;
}

static void watchdog() {
  gLastWatchdog = gNow;
  if (gState != kWaiting && gState != kLost) return;
  console::event(gState == kWaiting ? "MPF connected" : "MPF is back: outputs on again");
  gState = kLive;
  if (!gGaveUp) machine::enableCoils();
  applyAux();
}

static void watchHost() {
  if (gState == kLive && (gNow - gLastWatchdog) > kHostTimeoutMs) {
    gState = kLost;
    gTimeouts++;
    outputsOff();
    console::event("MPF stopped answering: coils and flippers off");
  }
}

// Overcurrent: the I/O board drops the coil enable by itself. Re-arm (the
// I/O layer waits 2 s after a trip), but not for ever.
static void watchTrips() {
  if (gState != kLive || gGaveUp || !machine::coilsTripped()) return;
  if ((gNow - gLastTrip) > kTripForgetMs) gTrips = 0;
  gLastTrip = gNow;
  if (++gTrips > kMaxTrips) {
    gGaveUp = true;
    machine::disableCoils();
    console::event("MPF: coil overcurrent keeps coming back, coils stay off until MPF restarts");
    return;
  }
  console::event("MPF: coil enable dropped (overcurrent?), arming again");
  machine::enableCoils();
}

// ---------------------------------------------------------------- protocol
// Whole length of the command in gBuf, 0 = more bytes needed to tell,
// -1 = unknown command
static int commandLength() {
  switch (gBuf[0]) {
    case kGetHardware: case kGetVersion: case kGetApiVersion: case kGetLampCount: case kGetCoilCount:
    case kGetSoundCount: case kGetDisplayCount: case kGetGameInfo: case kGetSwitchCount:
    case kGetLightCount: case kGetChangedSwitch: case kReset: case kWatchdog:
      return 1;
    case kGetDisplayInfo: case kGetLamp: case kLampOn: case kLampOff: case kGetCoil: case kCoilOn:
    case kCoilOff: case kCoilPulse: case kGetSwitch: case kStopSounds:
      return 2;
    case kSetPulseTime: case kSetRecycleTime: case kPlaySound: case kSetVolume:
      return 3;
    case kSetRule:
      return 11;
    case kFadeLights:                        // first light (2), fade ms (2), count, values
      return gLen < 6 ? 0 : 6 + gBuf[5];
    case kPlayFile: case kSpeak:             // track, flags, text, 0
      return (gLen >= 4 && gBuf[gLen - 1] == 0) ? gLen : 0;
    default:
      if (gBuf[0] >= kDisplay0 && gBuf[0] <= kDisplay6) return gLen < 2 ? 0 : 2 + gBuf[1];
      return -1;
  }
}

static void reply(uint8_t b) { gPort->write(&b, 1); }
static void replyText(const char *s) { gPort->write((const uint8_t *)s, strlen(s) + 1); }

static void execute() {
  const uint8_t *p = gBuf + 1;
  switch (gBuf[0]) {
    case kGetHardware:     replyText("ESP32 Atari MPU"); break;
    case kGetVersion:      replyText("1.0"); break;
    case kGetApiVersion:   replyText("0.10"); break;
    case kGetGameInfo:     replyText("Atari Gen 2"); break;
    case kGetLampCount:    reply(machine::kNumLamps); break;
    case kGetCoilCount:    reply(kNumCoils); break;
    case kGetSoundCount:   reply(gSoundCount); break;
    case kGetDisplayCount: reply(kNumDisplays); break;
    case kGetSwitchCount:  reply(kNumSwitches); break;
    case kGetLightCount:   reply(0); reply(0); break;       // LED ports: not yet
    case kGetDisplayInfo: {
      bool ok = p[0] < kNumDisplays;
      uint8_t info[2] = { ok ? kDisplayTypeAscii : (uint8_t)0, ok ? machine::kDigits : (uint8_t)0 };
      gPort->write(info, 2);
      break;
    }

    case kGetLamp: reply(p[0] < machine::kNumLamps ? machine::lamp(p[0]) : 2); break;
    case kLampOn:  setLamp(p[0], true); break;
    case kLampOff: setLamp(p[0], false); break;
    case kFadeLights: break;

    case kGetCoil:
      if (isAux(p[0])) reply((gAuxWant >> (p[0] - kFirstAux)) & 1);
      else if (isLampCoil(p[0])) reply(machine::lamp(p[0] - kLampCoil));
      else reply(isCoil(p[0]) ? 0 : 2);
      break;
    case kCoilOn:    coilOn(p[0]); break;
    case kCoilOff:   coilOff(p[0]); break;
    case kCoilPulse: pulse(p[0]); break;
    case kSetPulseTime:
      if (p[0] < kNumCoils) gPulseMs[p[0]] = p[1];
      else if (isLampCoil(p[0])) gLampPulseMs[p[0] - kLampCoil] = p[1];
      break;
    case kSetRecycleTime: if (p[0] < kNumCoils) gRecycleMs[p[0]] = p[1]; break;
    case kSetRule:        setRule(p); break;

    case kGetSwitch:
      if (p[0] >= kNumSwitches || !exists(p[0])) {
        reply(2);
      } else {
        bool closed = closedNow(p[0]);
        setReported(p[0], closed);
        reply(closed);
      }
      break;
    case kGetChangedSwitch: reply(nextChange()); break;

    case kPlaySound:
      if (p[0] == 1 && p[1] >= 1 && p[1] <= gSoundCount && gPlaySound) gPlaySound(p[1]);
      break;
    case kStopSounds: stopSounds(p[0]); break;
    case kPlayFile:   playFile(p[0], p[1], (const char *)p + 2); break;
    case kSpeak: break;
    case kSetVolume: {
      audio::Voice v;
      if (voiceOf(p[0], v)) audio::setVoiceVolume(v, p[1]);
      break;
    }

    case kReset:    resetSession(); reply(0); break;
    case kWatchdog: watchdog(); reply(0); break;
    default:                                 // displays
      showText(gBuf[0] - kDisplay0, p + 1, p[0]);
      break;
  }
  gCommands++;
}

static void receive(uint8_t b) {
  gLastByte = gNow;
  if (gState == kFault && gLen == 0 && b != kReset) return;   // only a reset ends a fault
  bool text = gLen && (gBuf[0] == kPlayFile || gBuf[0] == kSpeak);
  if (gLen < sizeof(gBuf)) gBuf[gLen++] = b;
  else if (text && b == 0) gBuf[gLen - 1] = 0;                // over-long name: cut, but find its end
  int len = commandLength();
  if (len < 0) {
    console::eventf("MPF: unknown command %u, coils off until MPF restarts", gBuf[0]);
    gState = kFault;
    outputsOff();
    clearRules();
    gLen = 0;
    return;
  }
  if (len == 0 || gLen < len) return;
  execute();
  gLen = 0;
}

// ---------------------------------------------------------------- entry points
void begin(Stream &port, SoundFn playSound, uint8_t soundCount) {
  gPort = &port;
  gPlaySound = playSound;
  gSoundCount = soundCount;
  machine::reportSwitchOpens(true);
  resetSession();
}

void poll(uint32_t now) {
  gNow = now;
  // SW4 has no meaning here (SW4-6 = Wi-Fi is handled by the sketch)
  while (machine::nextOptionChange() != machine::kNoOptionChange) {}
  for (uint16_t budget = 1024; budget && gPort->available() > 0; budget--) receive((uint8_t)gPort->read());
  if (gLen && gPort->available() <= 0 && (now - gLastByte) > kPartialTimeoutMs) gLen = 0;
  watchHost();
  watchTrips();
  endTimedOutputs();
  repeatLoops();
}

bool hostAlive() { return gState == kLive; }

void printState(Print &out) {
  uint32_t lamps[2] = { 0, 0 }, switches[2] = { 0, 0 };
  for (uint8_t n = 0; n < 64; n++) {
    if (machine::lamp(n)) lamps[n >> 5] |= 1UL << (n & 31);
    if (machine::switchClosed(n)) switches[n >> 5] |= 1UL << (n & 31);
  }
  out.printf("STATE M %08lX%08lX %08lX%08lX %u\n", (unsigned long)lamps[1], (unsigned long)lamps[0],
             (unsigned long)switches[1], (unsigned long)switches[0],
             (machine::flippersEnabled() ? 1 : 0) | (machine::aux(1) ? 2 : 0) | (machine::coilsArmed() ? 4 : 0));
}

void printStatus(Print &out) {
  static const char *const kNames[] = { "waiting for MPF", "MPF connected", "MPF lost", "protocol fault" };
  out.printf("MPF mode: %s | commands %lu timeouts %lu rules %u trips %u%s\n", kNames[gState],
             (unsigned long)gCommands, (unsigned long)gTimeouts, gNumRules, gTrips, gGaveUp ? " (coils off)" : "");
}

}  // namespace mpf
