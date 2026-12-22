/**************************************************************************
    LedPorts.h - the four WS2812 ports J8-J11 (LED1-LED4) of the S3 MPU
    board, driven from a task on core 0 through the S3's RMT peripheral.

    Each port has its own count, mode, brightness and colour (saved):
      0 off, 1 solid colour, 2 follow the game (attract rainbow, game colour
      breathing, flashes on the big moments), 3 lamp mirror (LED n = lamp n,
      fading like a bulb), 4 test chase.
    Defaults: LED1 = follow the game, 8 LEDs;
    LED2 = lamp mirror, 64 LEDs, warm white;
    LED3/LED4 off.
 **************************************************************************/
#ifndef LED_PORTS_H
#define LED_PORTS_H

#include <Arduino.h>
#include "MusicModes.h"     // event numbers (MUSIC_EVENT_...)

#define LEDS_NUM_PORTS      4
#define LEDS_MAX_PER_PORT   300

#define LEDS_MODE_OFF       0
#define LEDS_MODE_SOLID     1
#define LEDS_MODE_GAME      2
#define LEDS_MODE_MIRROR    3
#define LEDS_MODE_TEST      4
#define LEDS_NUM_MODES      5

#define LEDS_CTX_OFF        0
#define LEDS_CTX_ATTRACT    1
#define LEDS_CTX_GAME       2
#define LEDS_CTX_GAMEOVER   3

void Leds_Begin();
void Leds_Update(unsigned long now);      // nothing to do: the LED task draws
void Leds_SetContext(byte context);
void Leds_Event(byte event);
// "LAMPFEED" from the old ESP32 page: accepted and ignored (the S3 draws
// the mirror itself). Returns true if it was one.
boolean Leds_HandleFeed(const char *cmd, const char *arg1);
// LEDS [port] / LEDCOUNT n [port] / LEDMODE m [port] / LEDBRIGHT b [port] /
// LEDCOLOR rrggbb [port]; port 1-4, default 1. Returns true if handled.
boolean Leds_HandleCommand(const char *cmd, const char *arg1, const char *arg2, Print &out);

#endif
