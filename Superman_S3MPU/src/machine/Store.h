/**************************************************************************
    Store.h - byte-addressed settings memory (the game's "EEPROM").

    A 1 KB RAM copy, saved to NVS flash as one blob. Writes only mark it
    dirty; Store::service() (from loop()) saves it once it has been quiet
    for a moment, inside io::enterQuiet() so no coil is energised and the
    digits are dark while the flash write stalls the CPU caches.
    A fresh board reads 0xFF everywhere, like an erased EEPROM.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace store {

constexpr uint16_t kSize = 1024;

void begin();
uint8_t read(uint16_t addr);
void write(uint16_t addr, uint8_t value);
void eraseAll();                 // everything back to 0xFF (factory reset)
void service(uint32_t now);      // call every loop()
void flushNow();                 // save at once (e.g. before a restart)
bool dirty();

}  // namespace store
