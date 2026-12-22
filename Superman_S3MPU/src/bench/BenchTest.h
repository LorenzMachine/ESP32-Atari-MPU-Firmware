/**************************************************************************
    BenchTest.h - first power-up / bench test mode.

    Entered when the MPU TEST button (~TEST, TP1) is held at power-up, or
    with the console command BENCH (from attract). The game does not run;
    the coils stay disarmed until ARM. Commands (USB serial, J14 UART or
    the web page), type HELP for the list:
      switches  SW (live monitor on/off), RAW (raw 165 reads)
      lamps     LAMP n 0|1, LAMPS 0|1, GROUP g hex, LAMPWALK
      coils     ARM, DISARM, COIL n ms, COILWALK, SOL1 n 0|1
      displays  DISP row digits, DISPALL d, DISPID, DISPCOUNT, DISPWALK
      sound     TONE, SOUNDLEVEL n
      watchdog  HB 0 (hold the I/O board in reset), HB 1
      other     STATUS, STATE, EXIT (restart into the game)
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace bench {

bool requestedAtPowerUp();          // MPU TEST button held now
void begin();                       // enter bench mode (from setup or BENCH)
bool active();
void loop();                        // instead of the game loop
void command(char *line, Print &out);

}  // namespace bench
