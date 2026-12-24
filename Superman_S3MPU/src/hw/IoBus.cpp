/**************************************************************************
    IoBus.cpp - native hardware layer of the S3 MPU board (see IoBus.h).

    Timing per 2.048 ms tick (8 sub-ticks of 256 us):
      every sub-tick   : read the switch column put on IOBA at the end of
                         the previous sub-tick, write changed lamp groups,
                         put the next column on IOBA
      sub-tick 0       : display digit (digits off, 6 x three-step row
                         writes, digit on), coil queue / SOL0, arm pulse,
                         one SOL1 refresh
      any sub-tick     : digit off once its on-time (brightness, 5-85 % of
                         the tick) is up, timed inside the sub-tick
    The timer ISR toggles WDOG_HB once per tick while the task is alive.

    I/O board reset rule (DESIGN_NOTES): while IORESET is active no strobe
    may be pulsed, because a CD4099 with R high and its strobe active
    drives the addressed output. So J4 strobe writes only happen once the
    heartbeat has run for HW_IORESET_RELEASE_MS, and stop the moment it
    is withheld.
 **************************************************************************/
#include "IoBus.h"
#include <SPI.h>
#include "esp32-hal-spi.h"
#include "soc/gpio_reg.h"
#include "soc/spi_struct.h"
#include "BoardPins.h"
#include "HwConfig.h"

namespace io {

// ------------------------------------------------------------------------
// State
// ------------------------------------------------------------------------
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static spi_t *gBus = nullptr;
static TaskHandle_t gTask = nullptr;
static hw_timer_t *gTimer = nullptr;
static volatile bool gTimerStarted = false;

// timer ISR / watchdog
static volatile uint32_t gIsrSubtick = 0;
static volatile uint8_t gAliveCountdown = 0;
static volatile bool gHbLevel = false;
static volatile bool gHbSkipped = true;     // set by the ISR when it withholds a toggle
static volatile bool gHoldUser = false;     // holdIoReset()
static volatile bool gHoldLoop = false;     // loop() stopped calling loopAlive()
static volatile bool gLoopRequired = false;
static volatile uint32_t gLoopLastMs = 0;
static bool gStrobesAllowed = false;        // task only
static uint32_t gHbOkSinceMs = 0;           // task only

// J4 word tables
static uint16_t gBdMap[256];
static uint16_t gBaMap[8];
static uint16_t gHbLedBit = 0;

// lamps
static volatile uint8_t gLampWant[8];
static uint8_t gLampWritten[8];
static uint8_t gLampRefresh = 0;

// SOL1 outputs 0-6
static volatile uint8_t gSol1Want = 0;
static uint8_t gSol1Refresh = 0;

// displays
static volatile uint8_t gDigits[6][6];
static volatile bool gDispOn = true;
static uint8_t gDigitIndex = 0;
static uint8_t gLastDd = 0x0F;
static volatile uint16_t gDigitOnUs = (uint32_t)HW_DIGIT_DUTY_DEFAULT * HW_SUBTICK_US * HW_SUBTICKS_PER_TICK / 100;
static bool gDigitLit = false;
static uint32_t gDigitLitAt = 0;

// switches
static volatile uint8_t gSwNow[8];
static volatile uint8_t gRaw[8];
static uint8_t gCand[8], gCandCount[8];
static uint8_t gPrimeColumns = 0;
// The column actually on IOBA, and whether it has stayed there (no other J4
// write) since it went out. Reads are filed under this column, never under
// the sub-tick number, so a late or skipped sub-tick can't shift switches
// into the wrong column.
static uint8_t gBusCol = 0;
static bool gBusColOk = false;
static uint8_t gU6ToOrig[256];
static volatile uint8_t gOptions = 0;
static volatile uint16_t gRawLast = 0xFFFF;
static volatile bool gTestDown = false;
static uint8_t gTestCand = 0;
#define SW_QUEUE 64
static uint8_t gSwQ[SW_QUEUE];
static volatile uint8_t gSwHead = 0, gSwTail = 0;
static uint16_t gSwDrops = 0;
static const AutoFire *volatile gAuto = nullptr;
static volatile uint8_t gAutoActive = 0;
static uint32_t gAutoLast[16];              // tick each coil last auto-fired (task only)
static volatile bool gReportOpens = false;

// coils
struct CoilEntry { uint8_t coil; uint16_t ticks; };
#define COIL_QUEUE 32
static CoilEntry gCoilQ[COIL_QUEUE];
static volatile uint8_t gCoilFirst = 0, gCoilLast = 0;
static volatile bool gCoilsEnabled = false;
enum { ARM_IDLE, ARM_RAISE, ARM_RELEASE };
static volatile uint8_t gArmState = ARM_IDLE;
static volatile bool gArmRequested = false;
static volatile uint32_t gArmNotBefore = 0;
static volatile uint8_t gArmVerify = 0;
static volatile bool gDisarmPending = false;
static volatile uint8_t gCurCoil = 0;
static uint16_t gCurTicks = 0;
static uint8_t gGapTicks = 0;
static volatile bool gDisableAsserted = true;
static volatile uint16_t gTripCount = 0;
static volatile bool gTripEvent = false;
static volatile uint32_t gLastTripMs = 0;
static volatile bool gQuiet = false;

// stats
static volatile uint32_t gTicks = 0;
static uint32_t gOverruns = 0;
static uint32_t gMaxSubtickUs = 0;

static inline uint16_t msToTicks(uint32_t ms) {   // whole 2.048 ms ticks
  uint32_t ticks = (ms * 125UL + 255UL) / 256UL;
  if (ticks == 0) ticks = 1;
  if (ticks > 0xFFFF) ticks = 0xFFFF;
  return (uint16_t)ticks;
}

// ------------------------------------------------------------------------
// Pins and SPI
// ------------------------------------------------------------------------
static inline void IRAM_ATTR pinHigh(int pin) {
  if (pin < 32) REG_WRITE(GPIO_OUT_W1TS_REG, 1UL << pin);
  else REG_WRITE(GPIO_OUT1_W1TS_REG, 1UL << (pin - 32));
}
static inline void IRAM_ATTR pinLow(int pin) {
  if (pin < 32) REG_WRITE(GPIO_OUT_W1TC_REG, 1UL << pin);
  else REG_WRITE(GPIO_OUT1_W1TC_REG, 1UL << (pin - 32));
}
// RCLK / ~PL pulse: the read-back makes sure the first write has reached the
// pin before the second one; ~100 ns wide, HCT595 needs 20 ns.
static inline void pulseHigh(int pin) {
  pinHigh(pin);
  (void)REG_READ(GPIO_OUT_REG);
  __asm__ __volatile__("nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop;");
  pinLow(pin);
}

static inline void latchJ4(uint16_t word) {
  spiTransferShortNL(gBus, word);
  pulseHigh(pins::kJ4Latch);
}
static inline void latchDisp(uint16_t word) {
  spiTransferShortNL(gBus, word);
  pulseHigh(pins::kDispLatch);
}
// The 165s shift on the rising clock edge. In SPI mode 0 the S3 also samples
// MISO on the rising edge, which races the shift: on the real board every
// bit came in one place late (SD1 read as SD0, SD3 as SD2, SD0 as SD4). So:
//  - U6 D7 is on Q7 as soon as ~PL goes high: read it straight off the pin;
//  - then clock 16 bits in mode 1, which samples on the falling edge, half a
//    clock after each shift, when Q7 has settled. Those are U6 D6 ... U7 D0
//    followed by U7's serial input (tied to GND).
// Mode 0 is put back at once for the 595 writes (they latch on the rising edge).
static inline uint16_t readInputs() {
  pinLow(pins::kInLoad);
  (void)REG_READ(GPIO_OUT1_REG);
  __asm__ __volatile__("nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop;");
  pinHigh(pins::kInLoad);
  (void)REG_READ(GPIO_OUT1_REG);
  __asm__ __volatile__("nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop;"
                       "nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop; nop;");
  uint16_t d7 = (REG_READ(GPIO_IN_REG) >> pins::kSpiMiso) & 1;
  GPSPI2.user.ck_out_edge = 1;            // SPI mode 1 (CPOL 0, CPHA 1)
  uint16_t rest = spiTransferShortNL(gBus, 0x0000);
  GPSPI2.user.ck_out_edge = 0;            // SPI mode 0 again
  return (uint16_t)((d7 << 15) | (rest >> 1));
}

static void buildTables() {
  for (int v = 0; v < 256; v++) {
    uint16_t w = 0;
    for (int b = 0; b < 8; b++) if (v & (1 << b)) w |= (uint16_t)(1u << pins::kJ4BitBD[b]);
    gBdMap[v] = w;
    uint8_t orig = 0;                                   // original 0x1000+col layout
    for (int r = 0; r < 6; r++) if (v & (1 << pins::kU6BitSD[r])) orig |= (uint8_t)(1 << r);
    if (v & (1 << pins::kU6BitDisable)) orig |= 0x40;
    if (v & (1 << pins::kU6BitTest)) orig |= 0x80;
    gU6ToOrig[v] = orig;
  }
  for (int a = 0; a < 8; a++) {
    uint16_t w = 0;
    for (int b = 0; b < 3; b++) if (a & (1 << b)) w |= (uint16_t)(1u << pins::kJ4BitBA[b]);
    gBaMap[a] = w;
  }
}

static uint8_t decodeOptions(uint8_t u7) {
  uint8_t on = 0;
  for (int k = 0; k < 8; k++) if (!(u7 & (1 << pins::kU7BitOpt[k]))) on |= (uint8_t)(1 << k);
  return on;
}

// ------------------------------------------------------------------------
// J4 cycles: three latches (strobe idle, active, idle)
// ------------------------------------------------------------------------
static void j4Write(uint8_t ba, uint8_t bd, uint16_t activeStrobes) {
  gBusColOk = false;                      // IOBA no longer holds the switch column
  uint16_t base = gBaMap[ba & 7] | gBdMap[bd] | gHbLedBit;
  latchJ4(base | pins::kJ4Idle);
  latchJ4(base | activeStrobes);
  latchJ4(base | pins::kJ4Idle);
}
// lamp group g: IOLAMPWR low
static inline void writeLampGroup(uint8_t g, uint8_t bits) {
#if HW_LAMP_INVERT
  bits = ~bits;
#endif
  j4Write(g, bits, pins::kJ4SolWr1);
}
// SOL0: IOSOLWR0 high, IOBD = 4514 value
static inline void writeSol0(uint8_t v) {
  j4Write(0, v, pins::kJ4LampWr | pins::kJ4SolWr1 | pins::kJ4SolWr0);
}
// SOL1 output n: IOSOLWR1 low, IOBA = n, IOBD0 = state
static inline void writeSol1(uint8_t n, bool on) {
  j4Write(n, on ? 0x01 : 0x00, pins::kJ4LampWr);
}
static inline void selectColumn(uint8_t col) {
  latchJ4(gBaMap[col & 7] | pins::kJ4Idle | gHbLedBit);
  gBusCol = (uint8_t)(col & 7);
  gBusColOk = true;
}

// ------------------------------------------------------------------------
// Displays
// ------------------------------------------------------------------------
static inline void digitsOff() {
  latchDisp(pins::kDispStbAll | gLastDd);
  gDigitLit = false;
}

// Brightness: turns the lit digit off when its on-time is up. Called at
// the end of every serviced sub-tick. If the off point falls before the
// next sub-tick is serviced, it waits for it here (at most one sub-tick,
// once per tick), so the on-time has us resolution, not 256 us steps.
static void digitOffCheck(uint32_t subtickStart) {
  if (!gDigitLit) return;
  uint32_t now = micros();
  int32_t remain = (int32_t)(gDigitLitAt + gDigitOnUs - now);
  if (remain > 0) {
    int32_t untilNext = (int32_t)(subtickStart + HW_SUBTICK_US - now);
    if (remain > untilNext) return;          // a later sub-tick does it
    delayMicroseconds((uint32_t)remain);
  }
  digitsOff();
}

static void refreshDisplay() {
  uint8_t d = gDigitIndex;
  digitsOff();
  bool on = gDispOn && !gQuiet;
  uint8_t bcd = 0x0F;
  for (uint8_t row = 0; row < 6; row++) {
    bcd = on ? (gDigits[row][d] & 0x0F) : 0x0F;
    uint16_t w = pins::kDispStbAll | bcd;
    latchDisp(w);                                                   // DD, all ~STB high
    latchDisp(w & ~(uint16_t)(1u << (pins::kDispStbShift + row)));  // ~STBn low
    latchDisp(w);                                                   // ~STBn high: 4511 latches
  }
  gLastDd = bcd;
  if (on) {
#if HW_DISPLAY_DIGITS_REVERSED
    uint8_t sel = 5 - d;
#else
    uint8_t sel = d;
#endif
    latchDisp(pins::kDispStbAll | gLastDd | (uint16_t)(1u << (pins::kDispDigShift + sel)));
    gDigitLit = true;
    gDigitLitAt = micros();
  }
  gDigitIndex = (uint8_t)((d + 1) % 6);
}

// ------------------------------------------------------------------------
// Switches
// ------------------------------------------------------------------------
static void queueSwitch(uint8_t sw) {
  portENTER_CRITICAL(&gMux);
  uint8_t next = (uint8_t)((gSwTail + 1) % SW_QUEUE);
  if (next != gSwHead) {
    gSwQ[gSwTail] = sw;
    gSwTail = next;
  } else {
    gSwDrops++;
  }
  portEXIT_CRITICAL(&gMux);
}

static void pushCoil(uint8_t coil, uint16_t ticks, bool front) {
  portENTER_CRITICAL(&gMux);
  uint8_t next = (uint8_t)((gCoilLast + 1) % COIL_QUEUE);
  if (next != gCoilFirst) {
    if (front) {
      gCoilFirst = (uint8_t)((gCoilFirst + COIL_QUEUE - 1) % COIL_QUEUE);
      gCoilQ[gCoilFirst].coil = coil;
      gCoilQ[gCoilFirst].ticks = ticks;
    } else {
      gCoilQ[gCoilLast].coil = coil;
      gCoilQ[gCoilLast].ticks = ticks;
      gCoilLast = next;
    }
  }
  portEXIT_CRITICAL(&gMux);
}

static void scanColumn(uint8_t col, uint16_t raw16) {
  uint8_t orig = gU6ToOrig[raw16 >> 8];
  gRaw[col] = orig;
  gRawLast = raw16;
  gOptions = decodeOptions((uint8_t)raw16);

  if (col == 0) {
    // D6 = ~DISABLE: low while the coil-enable flip-flop is reset
    bool disableNow = !(orig & 0x40);
    if (!gStrobesAllowed || gArmState != ARM_IDLE) {
      // reset in progress or SOLENABLE pulse in progress: just track it
    } else if (gArmVerify) {
      gArmVerify--;                       // first read after the pulse = arm result
    } else if (disableNow && !gDisableAsserted && gCoilsEnabled) {
      gTripCount++;
      gTripEvent = true;
      gLastTripMs = millis();
    }
    gDisableAsserted = disableNow;
    uint8_t testNow = (orig & 0x80) ? 0 : 1;
    if (testNow == gTestCand) {
      if (testNow && !gTestDown) queueSwitch(kTestButtonEvent);
      gTestDown = testNow;
    }
    gTestCand = testNow;
  }

  uint8_t closed = (uint8_t)((~orig) & 0x3F);
  if (gPrimeColumns & (1 << col)) {
    // first read after start-up: switches already closed make no event
    gPrimeColumns &= (uint8_t)~(1 << col);
    gSwNow[col] = gCand[col] = closed;
    gCandCount[col] = HW_SWITCH_DEBOUNCE_SCANS;
    return;
  }
  if (closed != gCand[col]) {
    gCand[col] = closed;
    gCandCount[col] = 1;
    return;
  }
  if (gCandCount[col] < HW_SWITCH_DEBOUNCE_SCANS) {
    gCandCount[col]++;
    if (gCandCount[col] < HW_SWITCH_DEBOUNCE_SCANS) return;
  }
  uint8_t newlyClosed = closed & (uint8_t)~gSwNow[col];
  uint8_t newlyOpened = gSwNow[col] & (uint8_t)~closed;
  gSwNow[col] = closed;
  if (newlyOpened && gReportOpens) {
    for (uint8_t row = 0; row < 6; row++) {
      if (newlyOpened & (1 << row)) queueSwitch((uint8_t)((col * 8 + row) | kOpenedFlag));
    }
  }
  if (!newlyClosed) return;

  const AutoFire *list = gAuto;
  uint8_t active = gAutoActive;
  for (uint8_t row = 0; row < 6; row++) {
    if (!(newlyClosed & (1 << row))) continue;
    uint8_t sw = (uint8_t)(col * 8 + row);
    queueSwitch(sw);
    if (!gCoilsEnabled || list == nullptr) continue;
    for (uint8_t i = 0; i < active; i++) {
      if (list[i].sw == sw) {
        uint8_t coil = list[i].coil;
        if (coil < HW_FIRST_COIL || coil > HW_LAST_COIL) break;
        if (list[i].recycleMs && (gTicks - gAutoLast[coil]) < msToTicks(list[i].recycleMs)) break;
        gAutoLast[coil] = gTicks;
        pushCoil(coil, msToTicks(list[i].ms), true);
        break;
      }
    }
  }
}

// ------------------------------------------------------------------------
// Coils
// ------------------------------------------------------------------------
static void updateCoils() {
  if (gDisarmPending) {
    // SOLDISABLE for one full tick, then back to the idle value
    gDisarmPending = false;
    writeSol1(HW_SOL1_SOLENABLE, false);
    writeSol0(0x00);
  } else {
    if (gCurTicks) {
      gCurTicks--;
      if (gCurTicks == 0) {
        gCurCoil = 0;
        gGapTicks = 1;                    // one tick with SOL0 idle between coils
      }
    } else if (gGapTicks) {
      gGapTicks--;
    } else if (gArmState == ARM_IDLE && !gQuiet) {
      portENTER_CRITICAL(&gMux);
      if (gCoilFirst != gCoilLast) {
        gCurCoil = gCoilQ[gCoilFirst].coil;
        gCurTicks = gCoilQ[gCoilFirst].ticks;
        gCoilFirst = (uint8_t)((gCoilFirst + 1) % COIL_QUEUE);
      }
      portEXIT_CRITICAL(&gMux);
    }
    // written every tick so the 4514 latch recovers after an upset
    writeSol0(gCurCoil ? gCurCoil : HW_SOL0_IDLE);
  }

  // SOLENABLE pulse: high for one tick, then low. Never held high, so an
  // overcurrent trip stays latched until the next enable.
  if (gArmState == ARM_RAISE) {
    writeSol1(HW_SOL1_SOLENABLE, true);
    gArmState = ARM_RELEASE;
  } else if (gArmState == ARM_RELEASE) {
    writeSol1(HW_SOL1_SOLENABLE, false);
    gArmState = ARM_IDLE;
    gArmVerify = 1;
  } else if (gArmRequested && (int32_t)(millis() - gArmNotBefore) >= 0 && gCurTicks == 0) {
    gArmRequested = false;
    gArmState = ARM_RAISE;
  }

  uint8_t out = gSol1Refresh;
  writeSol1(out, (gSol1Want >> out) & 1);
  gSol1Refresh = (uint8_t)((out + 1) % HW_NUM_SOL1_OUTPUTS);
}

// Called when the heartbeat is about to be withheld on purpose: disarm
// and drop the coil while the strobes may still be used.
static void emergencyOff() {
  if (gStrobesAllowed) {
    writeSol0(0x00);                      // SOLDISABLE: flip-flop reset
    writeSol1(HW_SOL1_SOLENABLE, false);
  }
  portENTER_CRITICAL(&gMux);
  gCoilFirst = gCoilLast;
  gCurCoil = 0;
  gCurTicks = 0;
  gGapTicks = 0;
  gArmState = ARM_IDLE;
  portEXIT_CRITICAL(&gMux);
}

// I/O board just came out of reset: every latch is clear
static void onIoRelease() {
  portENTER_CRITICAL(&gMux);
  gCoilFirst = gCoilLast;                 // nothing queued during the reset fires late
  gCurCoil = 0;
  gCurTicks = 0;
  gGapTicks = 0;
  gArmState = ARM_IDLE;
  gArmVerify = 0;
  gDisarmPending = true;                  // SOLDISABLE first
  if (gCoilsEnabled) {
    gArmRequested = true;
    if ((int32_t)(gArmNotBefore - millis()) < 0) gArmNotBefore = millis();
  }
  portEXIT_CRITICAL(&gMux);
  for (int g = 0; g < 8; g++) gLampWritten[g] = (uint8_t)~gLampWant[g];   // rewrite all
  gSol1Refresh = 0;
}

// ------------------------------------------------------------------------
// Timer ISR and task
// ------------------------------------------------------------------------
static void IRAM_ATTR onTimer() {
  uint32_t n = gIsrSubtick + 1;
  gIsrSubtick = n;
  if ((n & (HW_SUBTICKS_PER_TICK - 1)) == 0) {
    if (gAliveCountdown && !gHoldUser && !gHoldLoop) {
      gHbLevel = !gHbLevel;
      if (gHbLevel) pinHigh(pins::kWdogHb);
      else pinLow(pins::kWdogHb);
    } else {
      gHbSkipped = true;
    }
  }
  if (gAliveCountdown) gAliveCountdown--;
  BaseType_t woken = pdFALSE;
  if (gTask) vTaskNotifyGiveFromISR(gTask, &woken);
  if (woken) portYIELD_FROM_ISR();
}

static void startTimer() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  gTimer = timerBegin(1000000);
  if (!gTimer) return;
  timerAttachInterrupt(gTimer, &onTimer);
  timerAlarm(gTimer, HW_SUBTICK_US, true, 0);
#else
  gTimer = timerBegin(0, 80, true);       // 1 MHz
  if (!gTimer) return;
  timerAttachInterrupt(gTimer, &onTimer, true);
  timerAlarmWrite(gTimer, HW_SUBTICK_US, true);
  timerAlarmEnable(gTimer);
#endif
  gTimerStarted = true;
}

static void watchHeartbeat(uint32_t now) {
  // loop() watchdog
  if (gLoopRequired && !gHoldLoop && (now - gLoopLastMs) > HW_LOOP_TIMEOUT_MS) {
    emergencyOff();
    gHoldLoop = true;
  }
  if (gHoldUser && gStrobesAllowed) emergencyOff();

  if (gHbSkipped) {
    gHbSkipped = false;
    gStrobesAllowed = false;
    gHbOkSinceMs = 0;
    return;
  }
  if (!gStrobesAllowed) {
    if (gHbOkSinceMs == 0) gHbOkSinceMs = now ? now : 1;
    else if ((now - gHbOkSinceMs) >= HW_IORESET_RELEASE_MS) {
      gStrobesAllowed = true;
      onIoRelease();
    }
  }
}

static void serviceSubtick(uint8_t s, bool full) {
  uint32_t start = micros();
  uint32_t now = millis();
  // Read the column that has been on IOBA since the last sub-tick. If
  // something else used IOBA since (a coil write in a skipped sub-tick),
  // put the same column out again and read it next time.
  uint8_t nextCol = gBusCol;
  if (full && gBusColOk) {
    scanColumn(gBusCol, readInputs());
    nextCol = (uint8_t)((gBusCol + 1) & 7);
  }

  if (s == 0) {
    gTicks++;
    gHbLedBit = (gTicks & 0x100) ? pins::kJ4HbLed : 0;   // LED2 ~1 Hz
    watchHeartbeat(now);
    if (full) refreshDisplay();
    if (gStrobesAllowed) updateCoils();
  }
  if (!full) return;

  // Lamps: not on sub-tick 0, which already carries the display digit and
  // the coil writes, so every sub-tick stays well inside its 256 us
  if (gStrobesAllowed && s != 0) {
    for (uint8_t g = 0; g < 8; g++) {
      uint8_t want = gLampWant[g];
      if (want != gLampWritten[g]) {
        writeLampGroup(g, want);
        gLampWritten[g] = want;
      }
    }
    if ((gIsrSubtick % HW_LAMP_REFRESH_SUBTICKS) == 0) {
      uint8_t g = gLampRefresh;
      writeLampGroup(g, gLampWritten[g]);
      gLampRefresh = (uint8_t)((g + 1) & 7);
    }
  }
  selectColumn(nextCol);
  digitOffCheck(start);
}

static void ioTask(void *) {
  startTimer();
  uint32_t done = gIsrSubtick;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
    gAliveCountdown = HW_HB_TASK_GRACE_SUBTICKS;
    uint32_t target = gIsrSubtick;
    if (target - done > 64) {             // badly late (flash write?): drop the backlog
      gOverruns += target - done - 1;
      done = target - 1;
    }
    while (done != target) {
      bool last = (done + 1 == target);
      if (!last) gOverruns++;
      uint32_t t0 = micros();
      serviceSubtick((uint8_t)(done & (HW_SUBTICKS_PER_TICK - 1)), last);
      uint32_t dt = micros() - t0;
      if (dt > gMaxSubtickUs) gMaxSubtickUs = dt;
      done++;
    }
  }
}

// ------------------------------------------------------------------------
// Public API
// ------------------------------------------------------------------------
bool begin() {
  // Safe levels first. J4_OE high = all four 595s off (R4 pull-up does the
  // same until here); RN1 holds the strobes idle and IORESET active.
  pinMode(pins::kOutEnable, OUTPUT);
  digitalWrite(pins::kOutEnable, HIGH);
  pinMode(pins::kWdogHb, OUTPUT);
  digitalWrite(pins::kWdogHb, LOW);
  pinMode(pins::kJ4Latch, OUTPUT);
  digitalWrite(pins::kJ4Latch, LOW);
  pinMode(pins::kDispLatch, OUTPUT);
  digitalWrite(pins::kDispLatch, LOW);
  pinMode(pins::kInLoad, OUTPUT);
  digitalWrite(pins::kInLoad, HIGH);

  buildTables();
  for (int r = 0; r < 6; r++) for (int d = 0; d < 6; d++) gDigits[r][d] = 0x0F;
  memset((void *)gLampWant, 0, sizeof(gLampWant));
  memset(gLampWritten, 0, sizeof(gLampWritten));

  SPI.begin(pins::kSpiSck, pins::kSpiMiso, pins::kSpiMosi, -1);
  SPI.setFrequency(HW_SPI_HZ);
  SPI.setDataMode(SPI_MODE0);
  SPI.setBitOrder(MSBFIRST);
  gBus = SPI.bus();
  if (!gBus) return false;

  // Load "idle" into both chains while the outputs are still off, then
  // enable them. IORESET stays active: the heartbeat hasn't started.
  latchJ4(gBaMap[0] | pins::kJ4Idle);
  latchDisp(pins::kDispStbAll | 0x0F);
  digitalWrite(pins::kOutEnable, LOW);

  uint16_t raw = readInputs();
  gRawLast = raw;
  gOptions = decodeOptions((uint8_t)raw);
  gPrimeColumns = 0xFF;
  selectColumn(0);

  xTaskCreatePinnedToCore(ioTask, "io", 4096, nullptr, HW_IO_TASK_PRIORITY, &gTask, HW_IO_TASK_CORE);
  uint32_t t0 = millis();
  while (!gTimerStarted && (millis() - t0) < 200) delay(1);
  if (!gTimerStarted) return false;

  // Wait for the I/O board to come out of reset (the task enables the
  // strobes itself) and for one full switch scan
  t0 = millis();
  while (!gStrobesAllowed && (millis() - t0) < HW_IORESET_RELEASE_MS + 200) delay(2);
  delay(10);
  return gStrobesAllowed;
}

void loopAlive() {
  gLoopLastMs = millis();
  if (gHoldLoop) gHoldLoop = false;      // the loop is back: let the board out of reset
}
void requireLoopAlive(bool on) {
  gLoopLastMs = millis();
  gLoopRequired = on;
}
void holdIoReset(bool hold) { gHoldUser = hold; }

uint8_t popSwitchEvent() {
  uint8_t sw = kNoEvent;
  portENTER_CRITICAL(&gMux);
  if (gSwHead != gSwTail) {
    sw = gSwQ[gSwHead];
    gSwHead = (uint8_t)((gSwHead + 1) % SW_QUEUE);
  }
  portEXIT_CRITICAL(&gMux);
  return sw;
}
void pushSwitchEvent(uint8_t sw) {
  if (sw >= 64 && sw != kTestButtonEvent) return;
  queueSwitch(sw);
}
void clearSwitchEvents() {
  portENTER_CRITICAL(&gMux);
  gSwHead = gSwTail;
  portEXIT_CRITICAL(&gMux);
}
void reportOpens(bool on) { gReportOpens = on; }
bool switchClosed(uint8_t sw) {
  if (sw >= 64) return false;
  return (gSwNow[sw >> 3] >> (sw & 7)) & 1;
}
uint8_t switchColumn(uint8_t col) { return gSwNow[col & 7]; }
uint8_t rawColumn(uint8_t col) { return gRaw[col & 7]; }
void setAutoFire(const AutoFire *list, uint8_t count, uint8_t activeCount) {
  (void)count;
  portENTER_CRITICAL(&gMux);
  gAuto = list;
  gAutoActive = activeCount;
  portEXIT_CRITICAL(&gMux);
}
bool testButton() { return gTestDown; }
bool ioDisableAsserted() { return gDisableAsserted; }

bool queueCoil(uint8_t coil, uint16_t ms, bool front, bool evenIfDisabled) {
  if (coil < HW_FIRST_COIL || coil > HW_LAST_COIL || ms == 0) return false;
  if (!gCoilsEnabled && !evenIfDisabled) return false;
  pushCoil(coil, msToTicks(ms), front);
  return true;
}

void enableCoils() {
  portENTER_CRITICAL(&gMux);
  gCoilsEnabled = true;
  gDisarmPending = false;
  gArmVerify = 0;
  gArmRequested = true;
  uint32_t now = millis();
  gArmNotBefore = now;
  // after an overcurrent trip, never re-arm in a fast loop
  if (gTripCount && (now - gLastTripMs) < HW_REARM_HOLDOFF_MS) gArmNotBefore = gLastTripMs + HW_REARM_HOLDOFF_MS;
  portEXIT_CRITICAL(&gMux);
}

void disableCoils() {
  portENTER_CRITICAL(&gMux);
  gCoilsEnabled = false;
  gCoilFirst = gCoilLast;
  gCurCoil = 0;
  gCurTicks = 0;
  gGapTicks = 0;
  gArmState = ARM_IDLE;
  gArmRequested = false;
  gArmVerify = 0;
  gDisarmPending = true;                  // the task holds SOL0 = 0 for one tick
  portEXIT_CRITICAL(&gMux);
}

bool coilsEnabled() { return gCoilsEnabled; }
bool armPending() { return gArmRequested || gArmState != ARM_IDLE || gArmVerify != 0; }
bool coilsArmed() { return !gDisableAsserted; }
bool coilsTripped() { return gCoilsEnabled && !armPending() && gDisableAsserted; }
bool coilActive() { return gCurCoil != 0 || gCurTicks != 0 || gCoilFirst != gCoilLast; }
uint8_t currentCoil() { return gCurCoil; }

void setSol1(uint8_t output, bool on) {
  if (output >= HW_NUM_SOL1_OUTPUTS) return;
  portENTER_CRITICAL(&gMux);
  if (on) gSol1Want |= (uint8_t)(1 << output);
  else gSol1Want &= (uint8_t)~(1 << output);
  portEXIT_CRITICAL(&gMux);
}
bool sol1(uint8_t output) { return output < HW_NUM_SOL1_OUTPUTS && ((gSol1Want >> output) & 1); }

void setLamp(uint8_t n, bool on) {
  if (n >= 64) return;
  uint8_t bit = (uint8_t)(1 << (n & 7));
  portENTER_CRITICAL(&gMux);
  if (on) gLampWant[n >> 3] |= bit;
  else gLampWant[n >> 3] &= (uint8_t)~bit;
  portEXIT_CRITICAL(&gMux);
}
bool lamp(uint8_t n) { return n < 64 && ((gLampWant[n >> 3] >> (n & 7)) & 1); }
void setLampGroup(uint8_t g, uint8_t bits) { gLampWant[g & 7] = bits; }
uint8_t lampGroup(uint8_t g) { return gLampWant[g & 7]; }

void setDigit(uint8_t row, uint8_t d, uint8_t bcd) {
  if (row < 6 && d < 6) gDigits[row][d] = bcd & 0x0F;
}
uint8_t digit(uint8_t row, uint8_t d) { return (row < 6 && d < 6) ? gDigits[row][d] : 0x0F; }
void displaysOn(bool on) { gDispOn = on; }
uint8_t setDisplayDuty(uint8_t percent) {
  if (percent < HW_DIGIT_DUTY_MIN) percent = HW_DIGIT_DUTY_MIN;
  if (percent > HW_DIGIT_DUTY_MAX) percent = HW_DIGIT_DUTY_MAX;
  gDigitOnUs = (uint16_t)((uint32_t)percent * HW_SUBTICK_US * HW_SUBTICKS_PER_TICK / 100);
  return percent;
}

uint8_t optionSwitches() { return gOptions; }

bool enterQuiet(uint32_t timeoutMs) {
  uint32_t t0 = millis();
  while (coilActive() || gArmState != ARM_IDLE) {
    if ((millis() - t0) >= timeoutMs) return false;   // 0 = check once, never wait
    delay(1);
  }
  gQuiet = true;
  delay(3);                               // one tick: digits go dark, no coil starts
  if (coilActive()) {                     // a switch fired one in between
    gQuiet = false;
    return false;
  }
  return true;
}
void leaveQuiet() { gQuiet = false; }

bool takeOvercurrentEvent() {
  bool e = gTripEvent;
  gTripEvent = false;
  return e;
}

Stats stats() {
  Stats s;
  s.ticks = gTicks;
  s.overruns = gOverruns;
  s.maxSubtickUs = gMaxSubtickUs;
  s.coilTrips = gTripCount;
  s.switchQueueDrops = gSwDrops;
  s.raw = gRawLast;
  return s;
}

}  // namespace io
