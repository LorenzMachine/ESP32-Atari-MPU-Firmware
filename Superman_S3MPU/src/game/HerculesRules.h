/**************************************************************************
    HerculesRules.h - entry points of the Hercules rules (HerculesRules.cpp).
    The rules only use machine:: (src/machine/Machine.h).
 **************************************************************************/
#pragma once
#include <Arduino.h>

// Unasked lines from the game (remote test: "SW <n>")
typedef void (*HerculesEventFn)(const char *line);

void Hercules_Setup(HerculesEventFn eventOut);   // after machine::begin()
void Hercules_Loop();                            // every loop()
void Hercules_Command(char *line, Print &out);   // one remote command line
bool Hercules_GameRunning();

// The original sounds by number, for MPF mode
constexpr uint8_t kHerculesSounds = 17;
void Hercules_PlaySound(uint8_t number);
