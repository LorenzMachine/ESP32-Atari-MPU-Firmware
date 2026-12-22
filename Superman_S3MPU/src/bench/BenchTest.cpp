/**************************************************************************
    BenchTest.cpp - see BenchTest.h. Talks to io:: directly (this is a
    hardware test) and to machine:: for the display and sound helpers.
 **************************************************************************/
#include "BenchTest.h"
#include "../hw/IoBus.h"
#include "../hw/HwConfig.h"
#include "../machine/Machine.h"
#include "../console/Console.h"
#include "../net/Net.h"
#include "../can/CanBus.h"

namespace bench {

static bool gActive = false;
static bool gSwMonitor = true;
static uint8_t gLastCols[8];
static bool gLastTest = false, gLastDisable = false;
static uint8_t gLastOptions = 0;

enum Walk { WALK_NONE, WALK_LAMPS, WALK_COILS, WALK_DIGITS, WALK_COUNT };
static Walk gWalk = WALK_NONE;
static uint8_t gWalkIndex = 0;
static uint32_t gWalkTime = 0;

// a short test sound: the 1,000-point tick
static const machine::SoundStep kTone[] = {
  {0x5B,0xFB,8},{0x5B,0xEA,8},{0x5B,0xD9,8},{0x5B,0xC8,8},{0x5B,0xB7,8},{0x5B,0xA7,8},{0x5B,0x96,8},{0x5B,0x86,8},
  {0x5B,0x76,8},{0x5B,0x65,8},{0x5B,0x55,8},{0x5B,0x45,8},{0x5B,0x94,8},{0x5B,0xA4,8},{0x5B,0xC4,8},{0x5B,0xB4,8},
};

bool requestedAtPowerUp() { return io::testButton() || (io::rawColumn(0) & 0x80) == 0; }
bool active() { return gActive; }

static void showDisplayId() {
  // every digit of row n shows n: identifies the ~STB rows
  for (uint8_t row = 1; row <= 6; row++)
    for (uint8_t d = 0; d < 6; d++) machine::setDigit(row, d, row);
}

static void allLamps(bool on) { for (uint8_t g = 0; g < 8; g++) io::setLampGroup(g, on ? 0xFF : 0x00); }

void begin() {
  gActive = true;
  io::disableCoils();                 // nothing fires until ARM
  io::setSol1(0, false);
  io::setSol1(1, false);
  io::setAutoFire(nullptr, 0, 0);
  allLamps(false);
  showDisplayId();
  for (uint8_t c = 0; c < 8; c++) gLastCols[c] = io::switchColumn(c);
  gLastOptions = io::optionSwitches();
  console::event("BENCH MODE: coils disarmed. Type HELP. Displays show their row number (DISPID).");
}

static void printRaw(Print &out) {
  io::Stats s = io::stats();
  out.printf("raw U6:U7 %04X | columns (0 = closed; D6 ~DISABLE, D7 ~TEST):", s.raw);
  for (uint8_t c = 0; c < 8; c++) out.printf(" %02X", io::rawColumn(c));
  uint8_t on = io::optionSwitches();
  out.printf("\nSW4 ON positions:");
  for (uint8_t k = 0; k < 8; k++) if (on & (1 << k)) out.printf(" %u", k + 1);
  out.printf("%s | ~TEST %s | ~DISABLE %s (coils %s)\n", on ? "" : " none", io::testButton() ? "pressed" : "open",
             io::ioDisableAsserted() ? "low" : "high", io::coilsArmed() ? "armed" : "disarmed");
}

static void printHelp(Print &out) {
  out.println(F("Bench test commands:\n"
                "  STATUS | RAW | SW (switch monitor on/off) | STATE\n"
                "  LAMP n 0|1 | LAMPS 0|1 | GROUP g hh | LAMPWALK\n"
                "  ARM | DISARM | COIL n ms (4-15, 10-200 ms) | COILWALK (needs ARM) | SOL1 n 0|1\n"
                "  DISP row dddddd | DISPALL d|- | DISPID | DISPCOUNT | DISPWALK\n"
                "  TONE | SOUNDLEVEL n | HB 0 (hold I/O reset) | HB 1\n"
                "  STOP (stop a walk) | EXIT (restart into the game)"));
}

static void stopWalk() {
  gWalk = WALK_NONE;
}

void command(char *line, Print &out) {
  char *cmd = strtok(line, " ");
  if (!cmd) return;
  char *a1 = strtok(nullptr, " ");
  char *a2 = strtok(nullptr, " ");
  int v1 = a1 ? atoi(a1) : -1;
  int v2 = a2 ? atoi(a2) : -1;

  if (!strcmp(cmd, "HELP")) {
    printHelp(out);
  } else if (!strcmp(cmd, "STATUS")) {
    machine::printStatus(out);
    net::printStatus(out);
    canbus::printStatus(out);
    printRaw(out);
  } else if (!strcmp(cmd, "STATE")) {
    uint64_t lamps = 0, sw = 0;
    for (uint8_t n = 0; n < 64; n++) {
      if (io::lamp(n)) lamps |= 1ULL << n;
      if (io::switchClosed(n)) sw |= 1ULL << n;
    }
    out.printf("STATE B %08lX%08lX %08lX%08lX %u\n", (unsigned long)(lamps >> 32), (unsigned long)lamps,
               (unsigned long)(sw >> 32), (unsigned long)sw, (io::sol1(0) ? 1 : 0) | (io::sol1(1) ? 2 : 0) | (io::coilsArmed() ? 4 : 0));
  } else if (!strcmp(cmd, "RAW")) {
    printRaw(out);
  } else if (!strcmp(cmd, "SW")) {
    gSwMonitor = !gSwMonitor;
    out.printf("Switch monitor %s\n", gSwMonitor ? "on" : "off");
  } else if (!strcmp(cmd, "LAMP") && v1 >= 0 && v1 < 64 && v2 >= 0) {
    stopWalk();
    io::setLamp(v1, v2 != 0);
    out.println("OK");
  } else if (!strcmp(cmd, "LAMPS") && v1 >= 0) {
    stopWalk();
    allLamps(v1 != 0);
    out.println("OK");
  } else if (!strcmp(cmd, "GROUP") && v1 >= 0 && v1 < 8 && a2) {
    stopWalk();
    io::setLampGroup(v1, (uint8_t)strtoul(a2, nullptr, 16));
    out.println("OK");
  } else if (!strcmp(cmd, "LAMPWALK")) {
    gWalk = WALK_LAMPS;
    gWalkIndex = 0;
    gWalkTime = 0;
    out.println("Lamp walk: one lamp at a time, 0.5 s each (STOP ends it)");
  } else if (!strcmp(cmd, "ARM")) {
    io::enableCoils();
    out.println("SOLENABLE pulse sent; check ~DISABLE with RAW (high = armed)");
  } else if (!strcmp(cmd, "DISARM")) {
    stopWalk();
    io::disableCoils();
    out.println("OK");
  } else if (!strcmp(cmd, "COIL") && v1 >= HW_FIRST_COIL && v1 <= HW_LAST_COIL && v2 > 0) {
    if (!io::coilsEnabled()) {
      out.println("ERR NOT ARMED (type ARM first)");
      return;
    }
    io::queueCoil(v1, constrain(v2, 10, 200), true, false);
    out.printf("Coil %d %d ms\n", v1, constrain(v2, 10, 200));
  } else if (!strcmp(cmd, "COILWALK")) {
    if (!io::coilsEnabled()) {
      out.println("ERR NOT ARMED (type ARM first)");
      return;
    }
    gWalk = WALK_COILS;
    gWalkIndex = HW_FIRST_COIL;
    gWalkTime = 0;
    out.println("Coil walk: coils 4-15, 30 ms each, 1.5 s apart (STOP ends it)");
  } else if (!strcmp(cmd, "SOL1") && v1 >= 0 && v1 < HW_NUM_SOL1_OUTPUTS && v2 >= 0) {
    io::setSol1(v1, v2 != 0);
    out.println("OK");
  } else if (!strcmp(cmd, "DISP") && v1 >= 1 && v1 <= 6 && a2) {
    stopWalk();
    for (uint8_t d = 0; d < 6 && a2[d]; d++) machine::setDigit(v1, d, (a2[d] >= '0' && a2[d] <= '9') ? a2[d] - '0' : 0x0F);
    out.println("OK");
  } else if (!strcmp(cmd, "DISPALL") && a1) {
    stopWalk();
    for (uint8_t row = 1; row <= 6; row++)
      for (uint8_t d = 0; d < 6; d++) machine::setDigit(row, d, (a1[0] >= '0' && a1[0] <= '9') ? a1[0] - '0' : 0x0F);
    out.println("OK");
  } else if (!strcmp(cmd, "DISPID")) {
    stopWalk();
    showDisplayId();
    out.println("Every digit of row n shows n");
  } else if (!strcmp(cmd, "DISPCOUNT")) {
    gWalk = WALK_COUNT;
    gWalkIndex = 0;
    gWalkTime = 0;
    out.println("All digits count 0-9 together");
  } else if (!strcmp(cmd, "DISPWALK")) {
    gWalk = WALK_DIGITS;
    gWalkIndex = 0;
    gWalkTime = 0;
    out.println("An 8 walks left to right on every row: checks DIG1-6 order");
  } else if (!strcmp(cmd, "STOP")) {
    stopWalk();
    out.println("OK");
  } else if (!strcmp(cmd, "TONE")) {
    machine::playSound(kTone, sizeof(kTone) / sizeof(kTone[0]));
    out.println("1,000-point tick");
  } else if (!strcmp(cmd, "SOUNDLEVEL") && v1 >= 0) {
    machine::setSoundLevel(v1);
    out.println("OK");
  } else if (!strcmp(cmd, "HB") && v1 >= 0) {
    io::holdIoReset(v1 == 0);
    out.println(v1 == 0 ? "Heartbeat stopped: IORESET should go high within ~100 ms (lamps and coils off)"
                        : "Heartbeat running: the I/O board is released after ~150 ms");
  } else if (!strcmp(cmd, "EXIT")) {
    out.println("Restarting into the game");
    delay(100);
    ESP.restart();
  } else {
    out.println("ERR UNKNOWN (HELP lists the bench commands)");
  }
}

void loop() {
  uint32_t now = millis();

  // switch monitor: every change, with the raw column
  uint8_t sw;
  while ((sw = io::popSwitchEvent()) != io::kNoEvent) {
    if (sw == io::kTestButtonEvent) console::event("MPU TEST button pressed");
  }
  if (gSwMonitor) {
    for (uint8_t c = 0; c < 8; c++) {
      uint8_t now8 = io::switchColumn(c);
      uint8_t diff = now8 ^ gLastCols[c];
      if (!diff) continue;
      for (uint8_t r = 0; r < 6; r++) {
        if (diff & (1 << r)) console::eventf("SW %u %s (column %u row SD%u)", c * 8 + r, (now8 & (1 << r)) ? "closed" : "open", c, r);
      }
      gLastCols[c] = now8;
    }
    bool t = io::testButton(), d = io::ioDisableAsserted();
    if (t != gLastTest) console::eventf("~TEST %s", t ? "pressed" : "released");
    if (d != gLastDisable) console::eventf("~DISABLE %s (coils %s)", d ? "low" : "high", d ? "disarmed" : "armed");
    gLastTest = t;
    gLastDisable = d;
    uint8_t opt = io::optionSwitches();
    if (opt != gLastOptions) console::eventf("SW4 changed: ON mask %02X (bit n = position n+1)", opt);
    gLastOptions = opt;
  }

  switch (gWalk) {
    case WALK_LAMPS:
      if (now - gWalkTime >= 500) {
        gWalkTime = now;
        allLamps(false);
        io::setLamp(gWalkIndex, true);
        machine::setCredits(gWalkIndex);
        console::eventf("Lamp %u", gWalkIndex);
        gWalkIndex = (gWalkIndex + 1) % 64;
      }
      break;
    case WALK_COILS:
      if (now - gWalkTime >= 1500) {
        gWalkTime = now;
        if (!io::coilsEnabled()) {
          gWalk = WALK_NONE;
          break;
        }
        io::queueCoil(gWalkIndex, 30, true, false);
        machine::setCredits(gWalkIndex);
        console::eventf("Coil %u", gWalkIndex);
        gWalkIndex = (gWalkIndex >= HW_LAST_COIL) ? HW_FIRST_COIL : gWalkIndex + 1;
      }
      break;
    case WALK_DIGITS:
      if (now - gWalkTime >= 700) {
        gWalkTime = now;
        for (uint8_t row = 1; row <= 6; row++)
          for (uint8_t d = 0; d < 6; d++) machine::setDigit(row, d, d == gWalkIndex ? 8 : 0x0F);
        gWalkIndex = (gWalkIndex + 1) % 6;
      }
      break;
    case WALK_COUNT:
      if (now - gWalkTime >= 400) {
        gWalkTime = now;
        for (uint8_t row = 1; row <= 6; row++)
          for (uint8_t d = 0; d < 6; d++) machine::setDigit(row, d, gWalkIndex);
        gWalkIndex = (gWalkIndex + 1) % 10;
      }
      break;
    default:
      break;
  }
}

}  // namespace bench
