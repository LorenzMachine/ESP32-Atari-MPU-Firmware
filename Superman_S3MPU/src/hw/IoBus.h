/**************************************************************************
    IoBus.h - native hardware layer of the S3 MPU board.

    One FreeRTOS task pinned to core 1 owns the shared SPI bus. A hardware
    timer wakes it every 256 us; every 8th wake-up is one "tick" of the
    original 2.048 ms IRQ. Per tick it:
      - multiplexes one display digit (three-step row writes on U8/U9),
      - reads all 8 switch columns (one per sub-tick, through U6),
      - runs the coil queue (SOL0 = 4514 decoder, one coil at a time),
        the SOLENABLE arm pulse and the SOL1 refresh,
      - writes changed lamp groups (three-step strobe writes on U4/U5),
      - toggles WDOG_HB from the timer ISR (the IORESET watchdog).
    Everything else (game, audio, Wi-Fi, SD, CAN, LEDs) only talks to this
    module through the functions below, which are safe to call from any
    task: queues are guarded, the rest are single bytes.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace io {

constexpr uint8_t kTestButtonEvent = 0x7F;   // MPU ~TEST button (TP1)
constexpr uint8_t kNoEvent = 0xFF;
constexpr uint8_t kOpenedFlag = 0x80;        // switch number | this = it opened (reportOpens)

struct AutoFire {        // a switch that fires its coil from the I/O task
  uint8_t sw;
  uint8_t coil;
  uint16_t ms;
  uint16_t recycleMs;    // not again within this many ms of the last start (0 = no limit)
};

struct Stats {
  uint32_t ticks;          // 2.048 ms ticks since start
  uint32_t overruns;       // sub-ticks the task was late for
  uint32_t maxSubtickUs;   // longest sub-tick service
  uint16_t coilTrips;      // armed -> disarmed while enabled (overcurrent)
  uint16_t switchQueueDrops;
  uint16_t raw;            // last raw U6:U7 read (bit 15..8 = U6 D7..D0)
};

// Start-up: safe states, I/O board held in reset, then released with every
// latch written "off". Returns false if the timer or task failed to start.
bool begin();

// ---- watchdog
void loopAlive();                     // call from loop(); see HW_LOOP_TIMEOUT_MS
void requireLoopAlive(bool on);       // enforce it (off during setup / bench)
void holdIoReset(bool hold);          // bench: stop the heartbeat on purpose

// ---- switches (number = column * 8 + SD row, 0-63)
uint8_t popSwitchEvent();             // next closure, kNoEvent if none
void pushSwitchEvent(uint8_t sw);
void clearSwitchEvents();
void reportOpens(bool on);            // also queue openings of 0-63 (off at start: the game wants closures only)
bool switchClosed(uint8_t sw);
uint8_t switchColumn(uint8_t col);    // debounced, bit n = SD row n closed
uint8_t rawColumn(uint8_t col);       // last raw read, original format (0 = closed;
                                      // D6 = ~DISABLE, D7 = ~TEST)
void setAutoFire(const AutoFire *list, uint8_t count, uint8_t activeCount);
bool testButton();                    // ~TEST held
bool ioDisableAsserted();             // ~DISABLE low: coil flip-flop reset

// ---- coils: 4514 outputs 4-15, one at a time
bool queueCoil(uint8_t coil, uint16_t ms, bool front, bool evenIfDisabled);
void enableCoils();                   // SOLENABLE pulse; coils may fire
void disableCoils();                  // SOLDISABLE, queue dropped
bool coilsEnabled();
bool armPending();
bool coilsArmed();
bool coilsTripped();
bool coilActive();                    // a coil is energised or queued
uint8_t currentCoil();

// ---- SOL1 outputs 0-6 (0 = flipper relay, 1 = coin lockout)
void setSol1(uint8_t output, bool on);
bool sol1(uint8_t output);

// ---- lamps (number = group * 8 + bit, 0-63)
void setLamp(uint8_t lamp, bool on);
bool lamp(uint8_t lamp);
void setLampGroup(uint8_t group, uint8_t bits);
uint8_t lampGroup(uint8_t group);

// ---- displays: row 0-5 (= ~STB1-6), digit 0-5 (0 = leftmost),
// bcd 0-9, anything above 9 is blank on the 4511
void setDigit(uint8_t row, uint8_t digit, uint8_t bcd);
uint8_t digit(uint8_t row, uint8_t digit);
void displaysOn(bool on);             // false = every digit dark
// Digit on-time as % of its 2.048 ms slot (clamped to 5-85); returns the
// value used
uint8_t setDisplayDuty(uint8_t percent);

// ---- option switch SW4: bit n = position n+1, 1 = ON (closed)
uint8_t optionSwitches();

// ---- quiet window for flash writes: waits until no coil is energised or
// queued (up to timeoutMs), then darkens the digits. False on timeout.
bool enterQuiet(uint32_t timeoutMs);
void leaveQuiet();

// ---- events for the console (core-safe flags, cleared on read)
bool takeOvercurrentEvent();

Stats stats();

}  // namespace io
