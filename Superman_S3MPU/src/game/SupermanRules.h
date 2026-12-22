/**************************************************************************
    SupermanRules.h - entry points of the Superman rules (SupermanRules.cpp).
    The rules only use machine:: (src/machine/Machine.h).
 **************************************************************************/
#pragma once
#include <Arduino.h>

// Unasked lines from the game (remote test: "SW <n>")
typedef void (*SupermanEventFn)(const char *line);

void Superman_Setup(SupermanEventFn eventOut);   // after machine::begin()
void Superman_Loop();                            // every loop()
void Superman_Command(char *line, Print &out);   // one remote command line
bool Superman_GameRunning();
