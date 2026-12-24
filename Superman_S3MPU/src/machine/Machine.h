/**************************************************************************
    Machine.h - the game interface of the S3 MPU firmware.

    This is the whole contract between rules and hardware. Rules (the
    Superman C++ port in src/game, or a script VM later) only use these
    calls; they never see SPI, shift registers, I2S or tasks. Every call is
    non-blocking and uses small integer arguments, so it binds directly to
    a script VM's native-function table.

    Numbering follows the Atari Gen 2 manuals and the coin-door label:
      switch = column * 8 + SD row (0-63); machine::kTestButton = MPU TEST
      lamp   = group * 8 + bit (0-63)
      coil   = 4514 output 4-15 (only one at a time, as on the original)
      aux    = SOL1 output 0-6 (0 flipper relay, 1 coin lockout)
    Call machine::update() once per loop().
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace machine {

// ---------------------------------------------------------------- start-up
enum InitFlags : uint32_t {
  kInitOk          = 0,
  kInitIoFailed    = 0x01,   // timer/task did not start, or the I/O board never left reset
  kInitAudioFailed = 0x02,   // I2S could not start
  kInitFactoryReset = 0x04,  // (unused: SW4 no longer resets settings)
};
uint32_t begin();
void update(uint32_t now);           // every loop(): persistence, watchdog, reports

// ---------------------------------------------------------------- switches
constexpr uint8_t kNumSwitches = 64;
constexpr uint8_t kTestButton = 0x7F;
constexpr uint8_t kNoSwitch = 0xFF;
uint8_t nextSwitch();                // next closure event, kNoSwitch when none
void injectSwitch(uint8_t sw);       // as if it had closed (web test page etc.)
bool switchClosed(uint8_t sw);       // debounced state
bool testButtonHeld();
// Off by default. When on, nextSwitch() also reports a switch opening, as
// its number | kSwitchOpened (not for the TEST button).
constexpr uint8_t kSwitchOpened = 0x80;
void reportSwitchOpens(bool on);
void clearSwitchEvents();

// Switches whose coil fires from the I/O task the moment they close
// (thumpers, slings). The first `active` entries are live, and only while
// the coils are enabled.
// recycleMs (optional): not again within this long of the last start.
struct AutoFire { uint8_t sw; uint8_t coil; uint16_t ms; uint16_t recycleMs; };
void setAutoFire(const AutoFire *list, uint8_t count, uint8_t active);

// ---------------------------------------------------------------- coils
// Queued pulse. Ignored while the coils are disabled unless evenIfDisabled
// (counters, ball serve). Pulse lengths round up to 2.048 ms ticks.
void pulseCoil(uint8_t coil, uint16_t ms, bool evenIfDisabled = false);
void pulseCoilNow(uint8_t coil, uint16_t ms);   // jumps the queue (needs coils enabled)
void enableCoils();                  // SOLENABLE pulse: arms the I/O board's coil flip-flop
void disableCoils();                 // SOLDISABLE: disarmed, queue dropped
bool coilsEnabled();
bool coilsArmed();                   // ~DISABLE high
bool coilsTripped();                 // enabled but the flip-flop dropped (overcurrent / reset)

void setAux(uint8_t output, bool on);
bool aux(uint8_t output);
void setFlippers(bool enabled);      // aux 0
bool flippersEnabled();
void setCoinLockout(bool acceptCoins);  // aux 1, energised = coins accepted

// ---------------------------------------------------------------- lamps
constexpr uint8_t kNumLamps = 64;
void setLamp(uint8_t lamp, bool on);
bool lamp(uint8_t lamp);
void allLampsOff();

// ---------------------------------------------------------------- displays
// Four player displays (0-3) and the status display (credits left, ball /
// match right). Digit masks: bit 0 = rightmost digit, 1 = shown.
constexpr uint8_t kNumPlayerDisplays = 4;
constexpr uint8_t kDigits = 6;
constexpr uint32_t kMaxScore = 999999;
uint8_t setScore(uint8_t player, uint32_t value, bool blankLeadingZeros = true, uint8_t minDigits = 2);
void setScoreMask(uint8_t player, uint8_t mask);   // 0 = blank
uint8_t scoreMask(uint8_t player);
void setCredits(int value, bool on = true, bool bothDigits = true);
void setBallInPlay(int value, bool on = true, bool bothDigits = true);
void setMatch(int value, bool on = true, bool bothDigits = true);
void setDigit(uint8_t row, uint8_t digit, uint8_t bcd);  // row 1-6, digit 0-5 (0 = left), 0xF = blank
void blankAllDisplays();
// Display brightness: digit on-time as % of its slot, 5-85 (default 75).
// Saved; returns the value used.
uint8_t setBrightness(uint8_t percent);
uint8_t brightness();

// ---------------------------------------------------------------- sound
// The original sound generator, driven by register steps (Atari $1800 /
// $1820 values) exactly as the ROM did it.
struct SoundStep { uint8_t sound0; uint8_t sound1; uint16_t ms; };
void playSound(const SoundStep *steps, uint8_t count);
bool soundPlaying();
void stopSound();
void setSoundLevel(uint16_t percent);    // original sounds, 100 = original level

// ---------------------------------------------------------------- options
// Four option bytes in the original raw format (bit k = position k+1,
// 0 = ON), as the original CPU read them at $2000 + bank. All four live in
// flash; the console / web page and SW4 events change them.
uint8_t optionBank(uint8_t bank);
void setOptionBank(uint8_t bank, uint8_t raw);   // banks 0-3, saved
uint16_t optionsVersion();                       // changes whenever a bank does

// SW4 on the board. Its positions at power-up are ignored; each later
// change (debounced 100 ms) is one event: position 1-8, | kOptionOn when
// the position is now ON. The game decides what each position means.
constexpr uint8_t kNoOptionChange = 0;
constexpr uint8_t kOptionOn = 0x80;
uint8_t nextOptionChange();
// Board-level positions: the hook sees each SW4 event first and returns
// true to keep it from the game (the sketch uses SW4-6 for Wi-Fi)
typedef bool (*OptionHook)(uint8_t event);
void setOptionHook(OptionHook hook);
uint8_t optionSwitches();                        // debounced, bit k = position k+1 ON

// ---------------------------------------------------------------- settings memory
// Byte-addressed and persistent, as the game expects (unset byte reads 0,
// unset long reads the default).
uint8_t readByte(uint16_t addr);
void writeByte(uint16_t addr, uint8_t value);
uint32_t readU32(uint16_t addr, uint32_t defaultValue = 0);
void writeU32(uint16_t addr, uint32_t value);
void factoryReset();                 // everything back to "never written"

// ---------------------------------------------------------------- diagnostics
uint32_t tickCount();                // 2.048 ms ticks
void printStatus(Print &out);

}  // namespace machine
