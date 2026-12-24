/**************************************************************************
    Game.h - which game this firmware is built for.

    Change GAME below, or build with -DGAME=2 (tools/ota_update.ps1 has
    -Game Hercules for that). Everything outside src/game uses only the
    Game_... names here.
 **************************************************************************/
#pragma once

#define GAME_SUPERMAN   1
#define GAME_HERCULES   2

#ifndef GAME
#define GAME            GAME_SUPERMAN
#endif

#if GAME == GAME_SUPERMAN
  #include "SupermanRules.h"
  #define Game_Setup        Superman_Setup
  #define Game_Loop         Superman_Loop
  #define Game_Command      Superman_Command
  #define Game_Running      Superman_GameRunning
  #define Game_PlaySound    Superman_PlaySound
  #define kGameSounds       kSupermanSounds
  #define GAME_NAME         "Superman"      // page title (the Wi-Fi name is the board's: net/Net.h)
  #define GAME_VERSION_TAG  ""
#elif GAME == GAME_HERCULES
  #include "HerculesRules.h"
  #define Game_Setup        Hercules_Setup
  #define Game_Loop         Hercules_Loop
  #define Game_Command      Hercules_Command
  #define Game_Running      Hercules_GameRunning
  #define Game_PlaySound    Hercules_PlaySound
  #define kGameSounds       kHerculesSounds
  #define GAME_NAME         "Hercules"
  #define GAME_VERSION_TAG  " Hercules"
#else
  #error "GAME must be GAME_SUPERMAN or GAME_HERCULES"
#endif
