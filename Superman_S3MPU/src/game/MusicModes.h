/**************************************************************************
    MusicModes.h - game modes with music and effects from the microSD card
    (S3 MPU board: WAV voices mixed in software, see src/audio/Audio.h).

      Mode 0  Original: the game exactly as it was, no music.
      Mode 1  Music: an attract track, up to 5 game songs that roll one
              into the next, a game-over track, and effect tracks for the
              big moments (SUPERMAN complete, extra ball, special ...).
              The original sounds still play on top.
      Modes 2+ are reserved (MUSIC_NUM_MODES grows when they exist).

    microSD card (FAT32). Mode n uses folder n:
      /01/001.wav          attract track
      /01/002.wav-006.wav  game songs 1-5 (any missing ones are skipped)
      /01/007.wav          game over
      /01/010.wav-019.wav  effects, numbered by MusicEvent below
    Effects play on their own voice over the song (the song keeps going),
    so no separate copies of the effect files are needed.
 **************************************************************************/
#ifndef MUSIC_MODES_H
#define MUSIC_MODES_H

#include <Arduino.h>

#define MUSIC_MODE_ORIGINAL   0
#define MUSIC_MODE_1          1
#define MUSIC_NUM_MODES       2     // modes 0 .. MUSIC_NUM_MODES-1 can be picked

// Effect tracks: file number = MUSIC_EVENT_FIRST_FILE + event
#define MUSIC_EVENT_FIRST_FILE 10
enum MusicEvent {
  MUSIC_EVENT_GAME_START = 0,   // 010
  MUSIC_EVENT_SUPERMAN,         // 011 all eight letters made
  MUSIC_EVENT_EXTRA_BALL,       // 012 extra ball awarded
  MUSIC_EVENT_SPECIAL,          // 013 special awarded
  MUSIC_EVENT_REPLAY,           // 014 replay (score level, special as replay)
  MUSIC_EVENT_HIGH_SCORE,       // 015 new high score to date
  MUSIC_EVENT_TILT,             // 016 tilt (stops the songs until the next ball)
  MUSIC_EVENT_DROP_BANK,        // 017 all five drop targets down
  MUSIC_EVENT_SHOOT_AGAIN,      // 018 extra ball being played
  MUSIC_EVENT_MATCH,            // 019 match won
  MUSIC_NUM_EVENTS
};

void Music_Begin();                       // setup(), after machine::begin()
void Music_Update(unsigned long now);     // every loop()

// Where the game is (tracked in every mode, so a mode change acts at once)
void Music_Attract();
void Music_GameStart();
void Music_BallStart();
void Music_GameOver();
void Music_Off();                         // self test / remote test: silence
void Music_Event(byte event);             // one of MusicEvent

byte Music_GetMode();

// Remote commands (any machine state). Returns true if the command was a
// music one; the reply has then been printed to `out`.
boolean Music_HandleCommand(const char *cmd, const char *arg1, const char *arg2, Print &out, boolean gameRunning);

#endif
