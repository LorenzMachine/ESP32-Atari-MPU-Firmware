#include "Store.h"
#include <Preferences.h>
#include "../hw/IoBus.h"

namespace store {

static uint8_t gData[kSize];
static bool gDirty = false;
static uint32_t gDirtySince = 0;
static uint32_t gLastWrite = 0;
static Preferences gPrefs;

#define SAVE_AFTER_MS   400     // quiet time after the last write
#define SAVE_FORCE_MS   5000    // save even if writes keep coming
void begin() {
  static bool begun = false;             // the sketch reads the machine mode before machine::begin()
  if (begun) return;
  begun = true;
  memset(gData, 0xFF, sizeof(gData));
  if (gPrefs.begin("s3mpu", false)) {
    size_t len = gPrefs.getBytesLength("ee");
    if (len == kSize) gPrefs.getBytes("ee", gData, kSize);
  }
}

uint8_t read(uint16_t addr) { return addr < kSize ? gData[addr] : 0xFF; }

void write(uint16_t addr, uint8_t value) {
  if (addr >= kSize || gData[addr] == value) return;
  gData[addr] = value;
  uint32_t now = millis();
  if (!gDirty) gDirtySince = now;
  gDirty = true;
  gLastWrite = now;
}

void eraseAll() {
  memset(gData, 0xFF, sizeof(gData));
  gDirty = true;
  gDirtySince = gLastWrite = millis();
}

static void save(bool force) {
  // Normal saves never wait: if a coil is busy, try again next loop()
  bool quiet = io::enterQuiet(force ? 2000 : 0);
  if (!quiet && !force) return;
  gPrefs.putBytes("ee", gData, kSize);
  if (quiet) io::leaveQuiet();
  gDirty = false;
}

void service(uint32_t now) {
  if (!gDirty) return;
  if ((now - gLastWrite) >= SAVE_AFTER_MS || (now - gDirtySince) >= SAVE_FORCE_MS) save(false);
}

void flushNow() {
  if (gDirty) save(true);
}

bool dirty() { return gDirty; }

}  // namespace store
