/**************************************************************************
    MpfLink.h - Mission Pinball Framework (MPF) mode.

    MPF runs the game on a PC or Raspberry Pi; this board is its hardware.
    It answers MPF's own "lisy" platform (the LISY serial protocol, API
    0.10) on the USB-C port, so MPF needs no plug-in. See MPF.md.

    Numbers MPF uses:
      switch  0-63  column * 8 + SD row (rows 6 and 7 don't exist)
              64    the board's TEST button
      coil    4-15  the I/O board's decoded coils: pulses only, one at a time
              16-22 SOL1 outputs 0-6, can be held on (16 = flipper relay,
                    17 = coin lockout coil, energised = coins accepted)
      lamp    0-63  on/off (also as coil 100-163, as MPF allows)
      display 0-3   players 1-4;  4 = status (credits left, ball right)

    Safety: the coils are armed and the SOL1 outputs driven only while MPF
    sends its watchdog (every 0.5 s). kHostTimeoutMs without one switches
    them off; they come back if the same MPF session carries on.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace mpf {

constexpr uint32_t kHostTimeoutMs = 1500;

typedef void (*SoundFn)(uint8_t number);     // plays original sound 1..count

void begin(Stream &port, SoundFn playSound, uint8_t soundCount);   // after machine::begin()
void poll(uint32_t now);                     // every loop()
bool hostAlive();                            // MPF is running the machine
void printState(Print &out);                 // "STATE M ..." for the web page
void printStatus(Print &out);

}  // namespace mpf
