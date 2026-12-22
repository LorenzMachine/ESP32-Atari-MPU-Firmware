/**************************************************************************
    CanBus.h - CAN satellite bus on J6/J7 (SN65HVD230, TWAI), core 0.

    Provisional protocol (no satellite exists yet), 500 kbit/s, standard
    IDs, all little-endian:
      0x100  lamps     8 bytes, bit n = lamp n           (on change, and every 500 ms)
      0x101  switches  8 bytes, bit n = switch n closed  (on change, and every 500 ms)
      0x102  status    [0] game mode letter, [1] coils armed, [2..5] tick count
    Frames received are counted only. With no other node on the bus the
    controller sees no ACKs; it then backs off and keeps retrying quietly.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace canbus {

typedef char (*ModeFn)();     // 'A', 'G', 'T', 'R', 'B'

bool begin(ModeFn mode);
void printStatus(Print &out);

}  // namespace canbus
