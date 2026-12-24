/**************************************************************************
    Machine.cpp - the game interface on top of io:: (core 1 hardware task),
    audio:: (core 0) and store:: (NVS). See Machine.h.
 **************************************************************************/
#include "Machine.h"
#include "Store.h"
#include "../hw/IoBus.h"
#include "../hw/HwConfig.h"
#include "../audio/Audio.h"
#include "../console/Console.h"

// ------------------------------------------------------------------------
// Display layout (VERIFY on the machine)
// ------------------------------------------------------------------------
#define PLAYER_DISPLAY_ROWS   { 1, 2, 3, 4 }   // ~STB rows for players 1-4
#define STATUS_DISPLAY_ROW    5                // credits / ball-in-play / match
#define CREDIT_DIGIT_LEFT     0
#define BALL_DIGIT_LEFT       4
#define ALL_DIGITS_MASK       0x3F

// Option switch SW4 and the option banks.
// The game's settings are four option bytes in the original raw format
// (bit k = position k+1, 0 = ON), all kept in flash. They are changed from
// the console / web page, or by flipping a SW4 position while the machine
// is on: the positions SW4 is in at power-up are ignored, so settings made
// on the web page survive a power cycle. Each SW4 change (debounced) is
// handed to the game as an event (nextOptionChange), and the game decides
// what each position means.
#define OPT_DEBOUNCE_MS       100

// Settings memory map outside the game's (1-123), music (130-134) and
// LEDs (160-199)
#define EE_OPT_MAGIC          145
#define EE_OPT_BANK0          146     // banks 0-3 raw bytes (146-149)
#define EE_BRIGHTNESS         150     // display on-time %
#define OPT_MAGIC             0xC4
// Factory defaults (raw, 0 = ON): 20 credits max, 3 balls, special =
// replay, credits (not free play), match on | SUPERMAN 50,000, extra ball
// award = extra ball | 1 coin 1 credit on both chutes, high score on with
// 2 replays.
static const uint8_t kDefaultBanks[4] = { 0x03, 0x00, 0x02, 0x02 };

namespace machine {

static const uint8_t kPlayerRows[kNumPlayerDisplays] = PLAYER_DISPLAY_ROWS;
static uint8_t gBcd[6][6];        // [row 0-5][digit 0-5, 0 = leftmost]
static uint8_t gMask[6];          // bit 0 = rightmost digit shown
static uint8_t gBanks[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
static uint16_t gOptionsVersion = 0;
static uint8_t gSw4Stable = 0;       // debounced SW4 (1 = ON)
static uint8_t gSw4Seen = 0;
static uint32_t gSw4SeenSince = 0;
static uint8_t gOptEvents[8];
static uint8_t gOptFirst = 0, gOptCount = 0;
static uint8_t gBrightness = HW_DIGIT_DUTY_DEFAULT;
static OptionHook gOptionHook = nullptr;
static uint32_t gLastStatusMs = 0;

static void pushRow(uint8_t row) {
  for (uint8_t d = 0; d < kDigits; d++) {
    bool shown = gMask[row] & (1 << (kDigits - 1 - d));
    io::setDigit(row, d, shown ? gBcd[row][d] : 0x0F);
  }
}

static void loadOptionBanks() {
  if (store::read(EE_OPT_MAGIC) != OPT_MAGIC) {
    for (int b = 0; b < 4; b++) store::write(EE_OPT_BANK0 + b, kDefaultBanks[b]);
    store::write(EE_OPT_MAGIC, OPT_MAGIC);
  }
  for (int b = 0; b < 4; b++) gBanks[b] = store::read(EE_OPT_BANK0 + b);
  gOptionsVersion++;
}

static void loadBrightness() {
  uint8_t b = store::read(EE_BRIGHTNESS);
  if (b < HW_DIGIT_DUTY_MIN || b > HW_DIGIT_DUTY_MAX) b = HW_DIGIT_DUTY_DEFAULT;
  gBrightness = io::setDisplayDuty(b);
}

// SW4: a position change counts once it has been steady for
// OPT_DEBOUNCE_MS; each changed position becomes one event
static void watchOptionSwitches(uint32_t now) {
  uint8_t sw = io::optionSwitches();
  if (sw != gSw4Seen) {
    gSw4Seen = sw;
    gSw4SeenSince = now;
    return;
  }
  if (sw == gSw4Stable || (now - gSw4SeenSince) < OPT_DEBOUNCE_MS) return;
  uint8_t changed = sw ^ gSw4Stable;
  gSw4Stable = sw;
  for (uint8_t k = 0; k < 8; k++) {
    if (!(changed & (1 << k)) || gOptCount >= sizeof(gOptEvents)) continue;
    uint8_t ev = (uint8_t)((k + 1) | ((sw & (1 << k)) ? kOptionOn : 0));
    if (gOptionHook && gOptionHook(ev)) continue;
    gOptEvents[(gOptFirst + gOptCount) % sizeof(gOptEvents)] = ev;
    gOptCount++;
  }
}

uint32_t begin() {
  uint32_t flags = kInitOk;
  store::begin();
  for (int r = 0; r < 6; r++) {
    gMask[r] = 0;
    for (int d = 0; d < 6; d++) gBcd[r][d] = 0;
  }
  if (!io::begin()) flags |= kInitIoFailed;
  if (!audio::begin()) flags |= kInitAudioFailed;

  // SW4 as it is at power-up is the baseline: only later changes count
  gSw4Stable = gSw4Seen = io::optionSwitches();
  gSw4SeenSince = millis();
  loadOptionBanks();
  loadBrightness();
  return flags;
}

void update(uint32_t now) {
  io::loopAlive();
  store::service(now);
  watchOptionSwitches(now);
  if (io::takeOvercurrentEvent()) {
    console::usb().println(F("Coil overcurrent: the I/O board dropped the coil enable (~DISABLE low)"));
  }
  (void)gLastStatusMs;
}

// ---------------------------------------------------------------- switches
uint8_t nextSwitch() { return io::popSwitchEvent(); }
void injectSwitch(uint8_t sw) { io::pushSwitchEvent(sw); }
bool switchClosed(uint8_t sw) { return io::switchClosed(sw); }
bool testButtonHeld() { return io::testButton(); }
void reportSwitchOpens(bool on) { io::reportOpens(on); }
void clearSwitchEvents() { io::clearSwitchEvents(); }
void setAutoFire(const AutoFire *list, uint8_t count, uint8_t active) {
  static_assert(sizeof(AutoFire) == sizeof(io::AutoFire), "AutoFire layout");
  io::setAutoFire(reinterpret_cast<const io::AutoFire *>(list), count, active);
}

// ---------------------------------------------------------------- coils
void pulseCoil(uint8_t coil, uint16_t ms, bool evenIfDisabled) { io::queueCoil(coil, ms, false, evenIfDisabled); }
void pulseCoilNow(uint8_t coil, uint16_t ms) { io::queueCoil(coil, ms, true, false); }
void enableCoils() { io::enableCoils(); }
void disableCoils() { io::disableCoils(); }
bool coilsEnabled() { return io::coilsEnabled(); }
bool coilsArmed() { return io::coilsArmed(); }
bool coilsTripped() { return io::coilsTripped(); }
void setAux(uint8_t output, bool on) { io::setSol1(output, on); }
bool aux(uint8_t output) { return io::sol1(output); }
void setFlippers(bool enabled) { io::setSol1(0, enabled); }
bool flippersEnabled() { return io::sol1(0); }
void setCoinLockout(bool acceptCoins) { io::setSol1(1, acceptCoins); }

// ---------------------------------------------------------------- lamps
void setLamp(uint8_t n, bool on) { io::setLamp(n, on); }
bool lamp(uint8_t n) { return io::lamp(n); }
void allLampsOff() { for (uint8_t g = 0; g < 8; g++) io::setLampGroup(g, 0); }

// ---------------------------------------------------------------- displays
static uint8_t magnitudeMask(uint32_t value, uint8_t minDigits) {
  uint8_t digits = 1;
  while (value >= 10 && digits < kDigits) {
    value /= 10;
    digits++;
  }
  if (digits < minDigits) digits = minDigits;
  if (digits > kDigits) digits = kDigits;
  return (uint8_t)((1 << digits) - 1);
}

uint8_t setScore(uint8_t player, uint32_t value, bool blankLeadingZeros, uint8_t minDigits) {
  if (player >= kNumPlayerDisplays) return 0;
  uint8_t row = kPlayerRows[player] - 1;
  if (value > kMaxScore) value = kMaxScore;
  uint32_t remaining = value;
  for (int d = kDigits - 1; d >= 0; d--) {
    gBcd[row][d] = remaining % 10;
    remaining /= 10;
  }
  gMask[row] = blankLeadingZeros ? magnitudeMask(value, minDigits) : ALL_DIGITS_MASK;
  pushRow(row);
  return gMask[row];
}

void setScoreMask(uint8_t player, uint8_t mask) {
  if (player >= kNumPlayerDisplays) return;
  uint8_t row = kPlayerRows[player] - 1;
  gMask[row] = mask & ALL_DIGITS_MASK;
  pushRow(row);
}

uint8_t scoreMask(uint8_t player) {
  return player < kNumPlayerDisplays ? gMask[kPlayerRows[player] - 1] : 0;
}

static void setStatusField(uint8_t leftDigit, int value, bool on, bool bothDigits) {
  uint8_t row = STATUS_DISPLAY_ROW - 1;
  if (value < 0) value = 0;
  value %= 100;
  gBcd[row][leftDigit] = value / 10;
  gBcd[row][leftDigit + 1] = value % 10;
  uint8_t tensBit = 1 << (kDigits - 1 - leftDigit);
  uint8_t onesBit = 1 << (kDigits - 2 - leftDigit);
  uint8_t mask = gMask[row] & (uint8_t)~(tensBit | onesBit);
  if (on) {
    mask |= onesBit;
    if (bothDigits || value >= 10) mask |= tensBit;
  }
  gMask[row] = mask;
  pushRow(row);
}

void setCredits(int value, bool on, bool bothDigits) { setStatusField(CREDIT_DIGIT_LEFT, value, on, bothDigits); }
void setBallInPlay(int value, bool on, bool bothDigits) { setStatusField(BALL_DIGIT_LEFT, value, on, bothDigits); }
void setMatch(int value, bool on, bool bothDigits) { setStatusField(BALL_DIGIT_LEFT, value, on, bothDigits); }

void setDigit(uint8_t row, uint8_t digit, uint8_t bcd) {
  if (row < 1 || row > 6 || digit >= kDigits) return;
  gBcd[row - 1][digit] = bcd & 0x0F;
  gMask[row - 1] |= (uint8_t)(1 << (kDigits - 1 - digit));
  pushRow(row - 1);
}

uint8_t setBrightness(uint8_t percent) {
  gBrightness = io::setDisplayDuty(percent);
  store::write(EE_BRIGHTNESS, gBrightness);
  return gBrightness;
}
uint8_t brightness() { return gBrightness; }

void blankAllDisplays() {
  for (uint8_t row = 0; row < 6; row++) {
    gMask[row] = 0;
    pushRow(row);
  }
}

// ---------------------------------------------------------------- sound
void playSound(const SoundStep *steps, uint8_t count) {
  static_assert(sizeof(SoundStep) == sizeof(audio::Step), "SoundStep layout");
  audio::playSteps(reinterpret_cast<const audio::Step *>(steps), count);
}
bool soundPlaying() { return audio::stepsPlaying(); }
void stopSound() { audio::stopSteps(); }
void setSoundLevel(uint16_t percent) { audio::setSynthLevel(percent); }

// ---------------------------------------------------------------- options
uint8_t optionBank(uint8_t bank) { return bank < 4 ? gBanks[bank] : 0xFF; }
void setOptionBank(uint8_t bank, uint8_t raw) {
  if (bank > 3 || gBanks[bank] == raw) return;
  gBanks[bank] = raw;
  store::write(EE_OPT_BANK0 + bank, raw);
  gOptionsVersion++;
}
uint16_t optionsVersion() { return gOptionsVersion; }
uint8_t nextOptionChange() {
  if (!gOptCount) return kNoOptionChange;
  uint8_t ev = gOptEvents[gOptFirst];
  gOptFirst = (uint8_t)((gOptFirst + 1) % sizeof(gOptEvents));
  gOptCount--;
  return ev;
}
uint8_t optionSwitches() { return gSw4Stable; }
void setOptionHook(OptionHook hook) { gOptionHook = hook; }

// ---------------------------------------------------------------- settings memory
uint8_t readByte(uint16_t addr) {
  uint8_t value = store::read(addr);
  if (value == 0xFF) {             // unset: reads 0
    value = 0;
    store::write(addr, 0);
  }
  return value;
}
void writeByte(uint16_t addr, uint8_t value) { store::write(addr, value); }
uint32_t readU32(uint16_t addr, uint32_t defaultValue) {
  uint32_t value = ((uint32_t)store::read(addr + 3) << 24) | ((uint32_t)store::read(addr + 2) << 16) |
                   ((uint32_t)store::read(addr + 1) << 8) | store::read(addr);
  if (value == 0xFFFFFFFFUL) {
    value = defaultValue;
    writeU32(addr, value);
  }
  return value;
}
void writeU32(uint16_t addr, uint32_t value) {
  store::write(addr + 3, (uint8_t)(value >> 24));
  store::write(addr + 2, (uint8_t)(value >> 16));
  store::write(addr + 1, (uint8_t)(value >> 8));
  store::write(addr, (uint8_t)value);
}
void factoryReset() {
  store::eraseAll();
  loadOptionBanks();
  loadBrightness();
}

// ---------------------------------------------------------------- diagnostics
uint32_t tickCount() { return io::stats().ticks; }

void printStatus(Print &out) {
  io::Stats s = io::stats();
  audio::Stats a = audio::stats();
  out.printf("ticks %lu overruns %lu max-subtick %lu us trips %u swdrops %u raw %04X\n", (unsigned long)s.ticks,
             (unsigned long)s.overruns, (unsigned long)s.maxSubtickUs, s.coilTrips, s.switchQueueDrops, s.raw);
  out.printf("coils enabled %d armed %d tripped %d coil %u | SOL1 %c%c%c%c%c%c%c | SW4 on-mask %02X | test %d\n",
             io::coilsEnabled(), io::coilsArmed(), io::coilsTripped(), io::currentCoil(), io::sol1(0) ? '1' : '0',
             io::sol1(1) ? '1' : '0', io::sol1(2) ? '1' : '0', io::sol1(3) ? '1' : '0', io::sol1(4) ? '1' : '0',
             io::sol1(5) ? '1' : '0', io::sol1(6) ? '1' : '0', io::optionSwitches(), io::testButton());
  out.printf("banks A %02X B %02X C %02X D %02X (raw, 0 = ON) | brightness %u%% | audio i2s %d blocks %lu underruns %lu peak %u%% limited %u%% | SD %s\n",
             gBanks[0], gBanks[1], gBanks[2], gBanks[3], gBrightness, a.i2sOk, (unsigned long)a.blocks, (unsigned long)a.underruns, a.peakPercent, a.limitedPercent,
             audio::cardMounted() ? "mounted" : (audio::cardPresent() ? "present, not mounted" : "none"));
}

}  // namespace machine
