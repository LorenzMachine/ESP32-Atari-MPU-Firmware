/**************************************************************************
    LedPorts.cpp - WS2812 ports (see LedPorts.h). The output is four RMT
    channels drawn by a task on core 0, so nothing here can delay the game
    or the I/O task.
 **************************************************************************/
#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include "../machine/Machine.h"
#include "../hw/BoardPins.h"
#include "LedPorts.h"

/******************************************************
    Settings: port p at 160 + p * 8 (magic, count lo, count hi, mode,
    brightness, R, G, B)
*******************************************************/
#define EE_LEDS_BASE          160
#define LEDS_MAGIC            0xB8
#define FRAME_MS              20      // 50 frames a second
#define LED_TASK_CORE         0

struct PortConfig { uint16_t count; byte mode, bright, r, g, b; };
static const PortConfig kDefaults[LEDS_NUM_PORTS] = {
  { 8,  LEDS_MODE_GAME,   64, 0x00, 0x40, 0xFF },
  { 64, LEDS_MODE_MIRROR, 80, 0xFF, 0xB0, 0x60 },
  { 0,  LEDS_MODE_OFF,    64, 0xFF, 0xFF, 0xFF },
  { 0,  LEDS_MODE_OFF,    64, 0xFF, 0xFF, 0xFF },
};

static PortConfig Cfg[LEDS_NUM_PORTS];
static Adafruit_NeoPixel *Strip[LEDS_NUM_PORTS];
static uint16_t Allocated[LEDS_NUM_PORTS];
static byte MirrorLevel[LEDS_NUM_PORTS][64];
static SemaphoreHandle_t Lock = nullptr;

static volatile byte Ctx = LEDS_CTX_ATTRACT;
static volatile unsigned long CtxStart = 0;

/******************************************************
    Events: colour, pattern and length
*******************************************************/
#define PAT_FLASH     0
#define PAT_CHASE     1
#define PAT_RAINBOW   2
struct LedEffect { byte r, g, b, r2, g2, b2, pattern; byte priority; unsigned short ms; };
static const LedEffect Effects[MUSIC_NUM_EVENTS] = {
  {0x00, 0x30, 0xFF, 0xFF, 0x00, 0x00, PAT_CHASE,   1, 1500},  // game start: blue / red
  {0xFF, 0x00, 0x00, 0x00, 0x30, 0xFF, PAT_CHASE,   8, 3000},  // SUPERMAN: red / blue
  {0x00, 0xFF, 0x20, 0, 0, 0,          PAT_FLASH,   6, 1500},  // extra ball: green
  {0xFF, 0xB0, 0x00, 0, 0, 0,          PAT_FLASH,   7, 2000},  // special: gold
  {0xFF, 0xB0, 0x00, 0, 0, 0,          PAT_FLASH,   4, 1500},  // replay: gold
  {0, 0, 0, 0, 0, 0,                   PAT_RAINBOW, 9, 3000},  // high score: rainbow
  {0xFF, 0x00, 0x00, 0, 0, 0,          PAT_FLASH,  10, 2000},  // tilt: red
  {0xFF, 0xFF, 0xFF, 0, 0, 0,          PAT_FLASH,   3,  800},  // drop bank: white
  {0x00, 0xFF, 0x20, 0, 0, 0,          PAT_FLASH,   2, 1000},  // shoot again: green
  {0xA0, 0x00, 0xFF, 0, 0, 0,          PAT_FLASH,   5, 1500},  // match: purple
};
static volatile byte EffectEvent = 0xFF;
static volatile unsigned long EffectStart = 0;

/******************************************************
    Drawing
*******************************************************/
static void Wheel(byte pos, byte &r, byte &g, byte &b) {
  if (pos < 85) { r = 255 - pos * 3; g = pos * 3; b = 0; }
  else if (pos < 170) { pos -= 85; r = 0; g = 255 - pos * 3; b = pos * 3; }
  else { pos -= 170; r = pos * 3; g = 0; b = 255 - pos * 3; }
}

static void SetLed(int p, uint16_t n, byte r, byte g, byte b, byte level = 255) {
  uint16_t scale = (uint16_t)(((uint16_t)Cfg[p].bright + 1) * ((uint16_t)level + 1) >> 8);
  Strip[p]->setPixelColor(n, (r * scale) >> 8, (g * scale) >> 8, (b * scale) >> 8);
}

static void Rainbow(int p, unsigned long now, byte speedShift, byte level = 255) {
  uint16_t count = Cfg[p].count;
  for (uint16_t n = 0; n < count; n++) {
    byte r, g, b;
    Wheel((byte)((now >> speedShift) + (uint32_t)n * 256 / count), r, g, b);
    SetLed(p, n, r, g, b, level);
  }
}

static void Fill(int p, byte r, byte g, byte b, byte level = 255) {
  for (uint16_t n = 0; n < Cfg[p].count; n++) SetLed(p, n, r, g, b, level);
}

static boolean DrawEffect(int p, unsigned long now) {
  byte ev = EffectEvent;
  if (ev >= MUSIC_NUM_EVENTS) return false;
  const LedEffect &e = Effects[ev];
  unsigned long t = now - EffectStart;
  if (t >= e.ms) return false;
  if (e.pattern == PAT_RAINBOW) {
    Rainbow(p, now, 1);
  } else if (e.pattern == PAT_CHASE) {
    unsigned long step = t / 80;
    for (uint16_t n = 0; n < Cfg[p].count; n++) {
      if (((n + step) / 2) % 2) SetLed(p, n, e.r, e.g, e.b);
      else SetLed(p, n, e.r2, e.g2, e.b2);
    }
  } else {
    if ((t / 62) % 2) Fill(p, 0, 0, 0);
    else Fill(p, e.r, e.g, e.b);
  }
  return true;
}

static void DrawPort(int p, unsigned long now) {
  const PortConfig &c = Cfg[p];
  if (!c.count) return;
  switch (c.mode) {
    case LEDS_MODE_OFF:
      Fill(p, 0, 0, 0);
      break;
    case LEDS_MODE_SOLID:
      Fill(p, c.r, c.g, c.b);
      break;
    case LEDS_MODE_MIRROR:
      for (uint16_t n = 0; n < c.count; n++) {
        if (n >= 64) { SetLed(p, n, 0, 0, 0); continue; }
        // fade towards the lamp state like a bulb (~120 ms)
        int level = MirrorLevel[p][n];
        level += machine::lamp((uint8_t)n) ? 45 : -45;
        level = constrain(level, 0, 255);
        MirrorLevel[p][n] = (byte)level;
        SetLed(p, n, c.r, c.g, c.b, (byte)level);
      }
      break;
    case LEDS_MODE_TEST: {
      Rainbow(p, now, 4, 32);
      uint16_t dot = (now / 150) % c.count;
      byte phase = (now / (150UL * c.count)) % 4;
      SetLed(p, dot, (phase == 0 || phase == 3) ? 255 : 0, (phase == 1 || phase == 3) ? 255 : 0, (phase >= 2) ? 255 : 0);
      break;
    }
    default:                              // follow the game
      if (Ctx == LEDS_CTX_OFF) {
        Fill(p, 0, 0, 0);
      } else if (DrawEffect(p, now)) {
      } else if (Ctx == LEDS_CTX_ATTRACT) {
        Rainbow(p, now, 4);
      } else if (Ctx == LEDS_CTX_GAMEOVER) {
        unsigned long t = now - CtxStart;
        byte level = (t >= 3000) ? 40 : 255 - (byte)(t * 215 / 3000);
        Fill(p, c.r, c.g, c.b, level);
      } else {
        unsigned short t = (now / 8) % 512;
        byte wave = (t < 256) ? t : 511 - t;
        Fill(p, c.r, c.g, c.b, 160 + wave * 95 / 255);
      }
      break;
  }
}

static void ApplyCount(int p) {
  uint16_t want = Cfg[p].count;
  if (want == Allocated[p]) return;
  // blank the old length first, so LEDs past the new end go dark
  if (Allocated[p]) {
    Strip[p]->clear();
    Strip[p]->show();
  }
  Strip[p]->updateLength(want ? want : 1);
  Allocated[p] = want;
}

static void LedTask(void *) {
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&last, pdMS_TO_TICKS(FRAME_MS));
    unsigned long now = millis();
    xSemaphoreTake(Lock, portMAX_DELAY);
    for (int p = 0; p < LEDS_NUM_PORTS; p++) {
      ApplyCount(p);
      if (!Cfg[p].count) continue;
      DrawPort(p, now);
      Strip[p]->show();
    }
    xSemaphoreGive(Lock);
  }
}

/******************************************************
    Hooks
*******************************************************/
static uint16_t Base(int p) { return EE_LEDS_BASE + p * 8; }

static void Save(int p) {
  uint16_t a = Base(p);
  machine::writeByte(a + 1, Cfg[p].count & 0xFF);
  machine::writeByte(a + 2, Cfg[p].count >> 8);
  machine::writeByte(a + 3, Cfg[p].mode);
  machine::writeByte(a + 4, Cfg[p].bright);
  machine::writeByte(a + 5, Cfg[p].r);
  machine::writeByte(a + 6, Cfg[p].g);
  machine::writeByte(a + 7, Cfg[p].b);
  machine::writeByte(a, LEDS_MAGIC);
}

void Leds_Begin() {
  Lock = xSemaphoreCreateMutex();
  for (int p = 0; p < LEDS_NUM_PORTS; p++) {
    uint16_t a = Base(p);
    if (machine::readByte(a) != LEDS_MAGIC) {
      Cfg[p] = kDefaults[p];
      Save(p);
    } else {
      Cfg[p].count = machine::readByte(a + 1) | (machine::readByte(a + 2) << 8);
      if (Cfg[p].count > LEDS_MAX_PER_PORT) Cfg[p].count = kDefaults[p].count;
      Cfg[p].mode = machine::readByte(a + 3);
      if (Cfg[p].mode >= LEDS_NUM_MODES) Cfg[p].mode = kDefaults[p].mode;
      Cfg[p].bright = machine::readByte(a + 4);
      Cfg[p].r = machine::readByte(a + 5);
      Cfg[p].g = machine::readByte(a + 6);
      Cfg[p].b = machine::readByte(a + 7);
    }
    Strip[p] = new Adafruit_NeoPixel(1, pins::kLedData[p], NEO_GRB + NEO_KHZ800);
    Strip[p]->begin();
    Allocated[p] = 0;
  }
  CtxStart = millis();
  xTaskCreatePinnedToCore(LedTask, "leds", 4096, nullptr, 2, nullptr, LED_TASK_CORE);
}

void Leds_Update(unsigned long) {}

void Leds_SetContext(byte context) {
  if (context == Ctx) return;
  Ctx = context;
  CtxStart = millis();
  if (context == LEDS_CTX_OFF || context == LEDS_CTX_ATTRACT) EffectEvent = 0xFF;
}

void Leds_Event(byte event) {
  if (event >= MUSIC_NUM_EVENTS || Ctx == LEDS_CTX_OFF) return;
  unsigned long now = millis();
  byte current = EffectEvent;
  if (current < MUSIC_NUM_EVENTS && (now - EffectStart) < Effects[current].ms &&
      Effects[event].priority < Effects[current].priority) return;
  EffectStart = now;
  EffectEvent = event;
}

boolean Leds_HandleFeed(const char *cmd, const char *) {
  return !strcmp(cmd, "LAMPFEED");
}

static boolean ParseHexColour(const char *text, byte &r, byte &g, byte &b) {
  if (!text || strlen(text) != 6) return false;
  char *end;
  unsigned long v = strtoul(text, &end, 16);
  if (*end) return false;
  r = v >> 16; g = v >> 8; b = v;
  return true;
}

boolean Leds_HandleCommand(const char *cmd, const char *arg1, const char *arg2, Print &out) {
  boolean status = !strcmp(cmd, "LEDS");
  boolean known = status || !strcmp(cmd, "LEDCOUNT") || !strcmp(cmd, "LEDMODE") || !strcmp(cmd, "LEDBRIGHT") ||
                  !strcmp(cmd, "LEDCOLOR");
  if (!known) return false;
  const char *portArg = status ? arg1 : arg2;
  int p = portArg ? atoi(portArg) - 1 : 0;
  if (p < 0 || p >= LEDS_NUM_PORTS) {
    out.println(F("ERR PORT"));
    return true;
  }
  if (status) {
    out.printf("LEDS %u %u %u %02X%02X%02X %u\n", Cfg[p].count, Cfg[p].mode, Cfg[p].bright, Cfg[p].r, Cfg[p].g, Cfg[p].b,
               LEDS_MAX_PER_PORT);
    return true;
  }
  if (!arg1) {
    out.println(F("ERR VALUE"));
    return true;
  }
  int value = atoi(arg1);
  xSemaphoreTake(Lock, portMAX_DELAY);
  boolean ok = true;
  if (!strcmp(cmd, "LEDCOUNT")) {
    if (value < 0 || value > LEDS_MAX_PER_PORT) ok = false;
    else Cfg[p].count = value;
  } else if (!strcmp(cmd, "LEDMODE")) {
    if (value < 0 || value >= LEDS_NUM_MODES) ok = false;
    else Cfg[p].mode = value;
  } else if (!strcmp(cmd, "LEDBRIGHT")) {
    if (value < 0 || value > 255) ok = false;
    else Cfg[p].bright = value;
  } else {
    byte r, g, b;
    if (!ParseHexColour(arg1, r, g, b)) ok = false;
    else { Cfg[p].r = r; Cfg[p].g = g; Cfg[p].b = b; }
  }
  xSemaphoreGive(Lock);
  if (!ok) {
    out.println(F("ERR VALUE"));
    return true;
  }
  Save(p);
  out.println(F("OK"));
  return true;
}
