/**************************************************************************
    MusicModes.cpp - the music modes (see MusicModes.h) on the S3 MPU
    board's audio voices (audio::play()/state()): what plays when,
    priorities, missing-file handling, saved settings and remote commands.
 **************************************************************************/
#include <Arduino.h>
#include "../machine/Machine.h"
#include "../audio/Audio.h"
#include "../console/Console.h"
#include "LedPorts.h"
#include "MusicModes.h"

/******************************************************
    Settings (130-134, clear of the game's 1-123)
*******************************************************/
#define EE_MUSIC_MAGIC        130
#define EE_MUSIC_MODE         131
#define EE_MUSIC_VOLUME       132
#define EE_MUSIC_SOUND_LEVEL  133
#define EE_MUSIC_ATTRACT      134
#define EE_MUSIC_MASTER       135
#define EE_MUSIC_LEVELS_FMT   136   // LEVELS_FMT once 132/133/135 hold 0-100 % values
#define MUSIC_MAGIC           0xA6
#define LEVELS_FMT            2

// All three volume settings are 0-100 % on an audio taper (the level goes
// with the square of the setting, like a volume pot: 50 % = a quarter).
#define DEFAULT_VOLUME        67    // music / effects: 67 % = the old 20 of 30
#define DEFAULT_SOUND_LEVEL   100   // original sounds in the music modes: 100 % = as loud as the original game
#define DEFAULT_MASTER        100   // overall: 100 % = 2x digital gain (the soft limiter catches peaks)
#define MAX_LEVEL             100
#define DEFAULT_ATTRACT       10    // attract track repeat: minutes, 0 = power-up only, 255 = loop
#define ATTRACT_LOOP          255

#define FILE_ATTRACT          1
#define FILE_FIRST_SONG       2
#define NUM_SONGS             5
#define FILE_GAME_OVER        7

// Callouts (the effect tracks) wait until the other sounds stop: the
// original sounds must have been quiet CALLOUT_QUIET_MS and any lower
// callout must have finished. After CALLOUT_MAX_WAIT_MS one plays anyway
// (over a long score count), interrupting a lower callout if need be.
#define CALLOUT_QUIET_MS      400
#define CALLOUT_MAX_WAIT_MS   3000
// The game-over track waits at least GAME_OVER_DELAY_MS after the game
// ends, GAME_OVER_GAP_MS after the last callout, and for the original
// sounds (the scores counting on) to be quiet CALLOUT_QUIET_MS.
#define GAME_OVER_DELAY_MS    1000
#define GAME_OVER_GAP_MS      1000

static byte Mode = MUSIC_MODE_ORIGINAL;
static byte Volume = DEFAULT_VOLUME;
static byte SoundLevel = DEFAULT_SOUND_LEVEL;
static byte Master = DEFAULT_MASTER;
static byte AttractRepeat = DEFAULT_ATTRACT;

// Which effect wins when two arrive together (higher interrupts lower)
static const byte EventPriority[MUSIC_NUM_EVENTS] = {
  1,    // game start
  8,    // SUPERMAN
  6,    // extra ball
  7,    // special
  4,    // replay
  9,    // high score
  10,   // tilt
  3,    // drop bank
  2,    // shoot again
  5,    // match
};

/******************************************************
    State
*******************************************************/
enum { CTX_OFF, CTX_ATTRACT, CTX_GAME, CTX_GAMEOVER };
enum { PK_NONE, PK_ATTRACT, PK_SONG, PK_EFFECT, PK_GAME_OVER, PK_PREVIEW };
static const char PlayingLetter[] = "NASEGP";

static byte Ctx = CTX_OFF;
static byte Playing = PK_NONE;            // what the music voice plays
static byte PlayingFolder = 0, PlayingFile = 0;
static byte LastError = 0;                // 6 = track not found (shown on the page)

static byte SongIndex = 0;                // 0-4 = file 002-006
static byte SongsMissing = 0;             // bit n: song n not on the card
static boolean SongsOn = false;           // game songs wanted (off after tilt)
static boolean AttractMissing = false;
static boolean AttractPending = false;
static boolean FirstAttract = true;
static unsigned long AttractLastPlay = 0;
static boolean GameOverPending = false;

static byte EffectPriority = 0;           // of the effect playing, 0 = none
static byte EffectEvent = 0xFF;
static unsigned short EffectsMissing = 0; // bit n: effect file for event n failed

static byte PendingEvent = 0xFF;          // callout waiting for the other sounds to stop
static unsigned long PendingSince = 0;
static unsigned long LastSynthTime = 0;   // last time an original sound was playing
static unsigned long EffectEndTime = 0;   // when the last callout finished
static unsigned long GameOverTime = 0;    // when the game ended
static void ResetMissing() {
  SongsMissing = 0;
  AttractMissing = false;
  EffectsMissing = 0;
}

static void TrackPath(char *path, byte folder, byte file) {
  snprintf(path, 16, "/%02u/%03u.wav", folder, file);
}

static void StartTrack(byte kind, byte folder, byte file) {
  char path[16];
  TrackPath(path, folder, file);
  audio::play(audio::kMusic, path);
  Playing = kind;
  PlayingFolder = folder;
  PlayingFile = file;
  Serial.print(F("Music "));
  Serial.println(path);
}

static void StopTrack() {
  if (Playing != PK_NONE) audio::stop(audio::kMusic);
  Playing = PK_NONE;
}

static void StopEffect() {
  if (EffectPriority) audio::stop(audio::kEffect);
  EffectPriority = 0;
  EffectEvent = 0xFF;
  PendingEvent = 0xFF;
}

static void StartEffect(byte event) {
  char path[16];
  TrackPath(path, Mode, MUSIC_EVENT_FIRST_FILE + event);
  audio::play(audio::kEffect, path);
  EffectPriority = EventPriority[event];
  EffectEvent = event;
}

static boolean SynthQuiet(unsigned long now) {
  return (now - LastSynthTime) >= CALLOUT_QUIET_MS;
}

static boolean GameOverReady(unsigned long now) {
  return !EffectPriority && PendingEvent == 0xFF && SynthQuiet(now) &&
         (now - GameOverTime) >= GAME_OVER_DELAY_MS && (now - EffectEndTime) >= GAME_OVER_GAP_MS;
}

static boolean StartNextSong() {
  for (byte tries = 0; tries < NUM_SONGS; tries++) {
    if (!(SongsMissing & (1 << SongIndex))) {
      StartTrack(PK_SONG, Mode, FILE_FIRST_SONG + SongIndex);
      return true;
    }
    SongIndex = (SongIndex + 1) % NUM_SONGS;
  }
  SongsOn = false;                        // no game songs on the card
  return false;
}

static void TrackEnded(boolean failed, unsigned long now) {
  byte kind = Playing;
  Playing = PK_NONE;
  if (failed) LastError = 6;
  switch (kind) {
    case PK_ATTRACT:
      AttractLastPlay = now;
      if (failed) AttractMissing = true;
      break;
    case PK_SONG:
      if (failed) SongsMissing |= (1 << SongIndex);
      SongIndex = (SongIndex + 1) % NUM_SONGS;
      break;
  }
}

void Music_Update(unsigned long now) {
  now = millis();                         // PendingSince / GameOverTime were taken from millis() after the caller's time
  // Music voice: finished or missing?
  if (Playing != PK_NONE) {
    audio::VoiceState st = audio::state(audio::kMusic);
    if (st == audio::kFailed) TrackEnded(true, now);
    else if (st == audio::kIdle) TrackEnded(false, now);
  }
  // Effect voice
  if (EffectPriority) {
    audio::VoiceState st = audio::state(audio::kEffect);
    if (st == audio::kFailed) {
      if (EffectEvent < MUSIC_NUM_EVENTS) EffectsMissing |= (1 << EffectEvent);
      LastError = 6;
      EffectPriority = 0;
      EffectEvent = 0xFF;
    } else if (st == audio::kIdle) {
      EffectPriority = 0;
      EffectEvent = 0xFF;
      EffectEndTime = now;
    }
  }

  // A waiting callout plays once the other sounds have stopped
  if (machine::soundPlaying()) LastSynthTime = now;
  if (PendingEvent != 0xFF) {
    byte event = PendingEvent;
    if (EffectsMissing & (1 << event)) {
      PendingEvent = 0xFF;                // the card doesn't have it
    } else if ((SynthQuiet(now) && !EffectPriority) || (now - PendingSince) >= CALLOUT_MAX_WAIT_MS) {
      PendingEvent = 0xFF;
      StartEffect(event);                 // replaces a lower callout still playing
    }
  }

  // Nothing on the music voice: what comes next depends on where the game is
  if (Mode == MUSIC_MODE_ORIGINAL || Playing != PK_NONE) return;
  switch (Ctx) {
    case CTX_ATTRACT:
      if (GameOverPending) {
        if (!GameOverReady(now)) break;   // after the high score / match callout and a pause
        GameOverPending = false;
        StartTrack(PK_GAME_OVER, Mode, FILE_GAME_OVER);
      } else if (!AttractMissing &&
                 (AttractPending || AttractRepeat == ATTRACT_LOOP ||
                  (AttractRepeat && (now - AttractLastPlay) >= (unsigned long)AttractRepeat * 60000UL))) {
        AttractPending = false;
        AttractLastPlay = now;
        StartTrack(PK_ATTRACT, Mode, FILE_ATTRACT);
      }
      break;
    case CTX_GAME:
      if (SongsOn) StartNextSong();
      break;
    case CTX_GAMEOVER:
      if (GameOverPending && GameOverReady(now)) {
        GameOverPending = false;
        StartTrack(PK_GAME_OVER, Mode, FILE_GAME_OVER);
      }
      break;
  }
}

/******************************************************
    Game hooks
*******************************************************/
static void ApplyLevels() {
  machine::setSoundLevel(Mode == MUSIC_MODE_ORIGINAL ? 100 : (uint16_t)SoundLevel * SoundLevel / 100);
  audio::setVoiceVolume(audio::kMusic, Volume);
  audio::setVoiceVolume(audio::kEffect, Volume);
  audio::setMasterVolume((uint16_t)((uint32_t)Master * Master * 2 / 100));   // 100 % -> 200 % gain
}

void Music_Begin() {
  if (machine::readByte(EE_MUSIC_MAGIC) != MUSIC_MAGIC) {
    machine::writeByte(EE_MUSIC_MODE, MUSIC_MODE_ORIGINAL);
    machine::writeByte(EE_MUSIC_VOLUME, DEFAULT_VOLUME);
    machine::writeByte(EE_MUSIC_SOUND_LEVEL, DEFAULT_SOUND_LEVEL);
    machine::writeByte(EE_MUSIC_ATTRACT, DEFAULT_ATTRACT);
    machine::writeByte(EE_MUSIC_MASTER, DEFAULT_MASTER);
    machine::writeByte(EE_MUSIC_LEVELS_FMT, LEVELS_FMT);
    machine::writeByte(EE_MUSIC_MAGIC, MUSIC_MAGIC);
  }
  if (machine::readByte(EE_MUSIC_LEVELS_FMT) != LEVELS_FMT) {
    // Saved by older firmware: music 0-30, original sounds 0-200 %, overall
    // 25-400 % stored / 4. Convert to the 0-100 % taper at the same loudness.
    byte v = machine::readByte(EE_MUSIC_VOLUME);
    byte s = machine::readByte(EE_MUSIC_SOUND_LEVEL);
    byte m = machine::readByte(EE_MUSIC_MASTER);
    v = v <= 30 ? (byte)((v * 100 + 15) / 30) : DEFAULT_VOLUME;
    s = s <= 200 ? (byte)min(100L, lroundf(sqrtf(s * 100.0f))) : DEFAULT_SOUND_LEVEL;
    m = (m >= 6 && m <= 100) ? (byte)min(100L, lroundf(sqrtf(m * 4 * 50.0f))) : DEFAULT_MASTER;
    machine::writeByte(EE_MUSIC_VOLUME, v);
    machine::writeByte(EE_MUSIC_SOUND_LEVEL, s);
    machine::writeByte(EE_MUSIC_MASTER, m);
    machine::writeByte(EE_MUSIC_LEVELS_FMT, LEVELS_FMT);
  }
  Mode = machine::readByte(EE_MUSIC_MODE);
  if (Mode >= MUSIC_NUM_MODES) Mode = MUSIC_MODE_ORIGINAL;
  Volume = machine::readByte(EE_MUSIC_VOLUME);
  if (Volume > MAX_LEVEL) Volume = DEFAULT_VOLUME;
  SoundLevel = machine::readByte(EE_MUSIC_SOUND_LEVEL);
  if (SoundLevel > MAX_LEVEL) SoundLevel = DEFAULT_SOUND_LEVEL;
  Master = machine::readByte(EE_MUSIC_MASTER);
  if (Master > MAX_LEVEL) Master = DEFAULT_MASTER;
  AttractRepeat = machine::readByte(EE_MUSIC_ATTRACT);
  if (AttractRepeat > 60 && AttractRepeat != ATTRACT_LOOP) AttractRepeat = DEFAULT_ATTRACT;
  ApplyLevels();
  console::usb().print(F("Music mode "));
  console::usb().println(Mode);
}

byte Music_GetMode() { return Mode; }

void Music_Attract() {
  Leds_SetContext(LEDS_CTX_ATTRACT);
  byte previous = Ctx;
  Ctx = CTX_ATTRACT;
  if (Playing == PK_SONG) StopTrack();    // an effect (high score ...) may finish
  if (FirstAttract) {
    FirstAttract = false;
    AttractPending = true;                // power-up: play the attract track once
  } else if (previous != CTX_ATTRACT) {
    AttractLastPlay = millis();           // the repeat time counts from here
  }
}

void Music_GameStart() {
  Leds_SetContext(LEDS_CTX_GAME);
  Ctx = CTX_GAME;
  if (Playing != PK_NONE) StopTrack();
  StopEffect();
  SongsMissing = 0;
  SongIndex = 0;
  SongsOn = true;
  GameOverPending = false;
  AttractPending = false;
  Music_Event(MUSIC_EVENT_GAME_START);
}

void Music_BallStart() {
  if (Ctx == CTX_GAME) SongsOn = true;    // back on after a tilt
}

void Music_GameOver() {
  Leds_SetContext(LEDS_CTX_GAMEOVER);
  Ctx = CTX_GAMEOVER;
  SongsOn = false;
  if (Playing == PK_SONG) StopTrack();
  GameOverPending = true;                 // after any callout and a pause (GameOverReady)
  GameOverTime = millis();
}

void Music_Off() {
  Leds_SetContext(LEDS_CTX_OFF);
  Ctx = CTX_OFF;
  SongsOn = false;
  GameOverPending = false;
  StopTrack();
  StopEffect();
}

void Music_Event(byte event) {
  Leds_Event(event);                      // the LED strips flash in every mode, Original too
  if (Mode == MUSIC_MODE_ORIGINAL || Ctx == CTX_OFF || event >= MUSIC_NUM_EVENTS) return;
  byte priority = EventPriority[event];
  if (EffectPriority && priority <= EffectPriority) return;
  if (PendingEvent != 0xFF && priority <= EventPriority[PendingEvent]) return;

  if (event == MUSIC_EVENT_TILT) {
    SongsOn = false;                      // the songs stop until the next ball
    if (Playing == PK_SONG) {
      StopTrack();
      SongIndex = (SongIndex + 1) % NUM_SONGS;
    }
  }
  if (EffectsMissing & (1 << event)) return;   // not on the card
  PendingEvent = event;                   // Music_Update plays it when the other sounds stop
  PendingSince = millis();
}

/******************************************************
    Remote commands

      MUSIC               -> MUSIC <mode> <modes> <volume> <level> <attract>
                             <card> <files> <playing> <folder> <file> <error>
                             card 1 = no card, 2 = card mounted
                             playing N none, A attract, S song, E effect,
                             G game over, P preview
      MODE <n>            0 original, 1 music (saved)
      MASTERVOL <0-100>   overall volume, % (saved)
      MUSICVOL <0-100>    music / effect volume, % (saved)
      SOUNDLEVEL <0-100>  original sounds in the music modes, % (saved)
      ATTRACTREPEAT <n>   0 power-up only, 1-60 minutes, 255 loop (saved)
      PLAY <file> [folder]  try a track (not during a game)
      STOPMUSIC           stop it (not during a game)
*******************************************************/
boolean Music_HandleCommand(const char *cmd, const char *arg1, const char *arg2, Print &out, boolean gameRunning) {
  if (!strcmp(cmd, "MUSIC")) {
    byte playing = Playing;
    if (playing == PK_NONE && EffectPriority) playing = PK_EFFECT;
    out.print(F("MUSIC "));
    out.print(Mode); out.print(' ');
    out.print(MUSIC_NUM_MODES); out.print(' ');
    out.print(Volume); out.print(' ');
    out.print(SoundLevel); out.print(' ');
    out.print(AttractRepeat); out.print(' ');
    out.print(audio::cardMounted() ? 2 : 1); out.print(' ');
    out.print(audio::cardFiles(Mode ? Mode : 1)); out.print(' ');
    out.print(PlayingLetter[playing]); out.print(' ');
    out.print(PlayingFolder); out.print(' ');
    out.print(PlayingFile); out.print(' ');
    out.print(LastError); out.print(' ');
    out.print(audio::cardMp3Files(Mode ? Mode : 1)); out.print(' ');
    out.println(Master);
    audio::rescanCard();                  // the page polls this: keeps the count fresh
    return true;
  }
  if (!strcmp(cmd, "SDLIST")) {
    audio::listCard(out);
    return true;
  }
  if (!strcmp(cmd, "SDDEBUG")) {
    audio::listCard(out, true);
    return true;
  }
  if (!strcmp(cmd, "SDTEST")) {
    audio::testCard();
    out.println(F("SD test started: results appear in the log in a few seconds"));
    return true;
  }
  if (!strcmp(cmd, "MODE")) {
    int mode = arg1 ? atoi(arg1) : -1;
    if (mode < 0 || mode >= MUSIC_NUM_MODES) {
      out.println(F("ERR MODE"));
      return true;
    }
    if (mode != Mode) {
      StopTrack();
      StopEffect();
      Mode = (byte)mode;
      machine::writeByte(EE_MUSIC_MODE, Mode);
      ResetMissing();
      if (Ctx == CTX_GAME) SongsOn = true;
      ApplyLevels();
      Serial.print(F("Music mode "));
      Serial.println(Mode);
    }
    out.println(F("OK"));
    return true;
  }
  if (!strcmp(cmd, "MUSICVOL") && arg1) {
    Volume = (byte)constrain(atoi(arg1), 0, MAX_LEVEL);
    machine::writeByte(EE_MUSIC_VOLUME, Volume);
    ApplyLevels();
    out.println(F("OK"));
    return true;
  }
  if (!strcmp(cmd, "MASTERVOL") && arg1) {
    Master = (byte)constrain(atoi(arg1), 0, MAX_LEVEL);
    machine::writeByte(EE_MUSIC_MASTER, Master);
    ApplyLevels();
    out.println(F("OK"));
    return true;
  }
  if (!strcmp(cmd, "SOUNDLEVEL") && arg1) {
    SoundLevel = (byte)constrain(atoi(arg1), 0, MAX_LEVEL);
    machine::writeByte(EE_MUSIC_SOUND_LEVEL, SoundLevel);
    ApplyLevels();
    out.println(F("OK"));
    return true;
  }
  if (!strcmp(cmd, "ATTRACTREPEAT") && arg1) {
    int repeat = atoi(arg1);
    if (repeat != ATTRACT_LOOP) repeat = constrain(repeat, 0, 60);
    AttractRepeat = (byte)repeat;
    machine::writeByte(EE_MUSIC_ATTRACT, AttractRepeat);
    out.println(F("OK"));
    return true;
  }
  if (!strcmp(cmd, "PLAY") || !strcmp(cmd, "STOPMUSIC")) {
    if (gameRunning) {
      out.println(F("ERR GAME IN PROGRESS"));
      return true;
    }
    if (cmd[0] == 'S') {
      StopTrack();
      StopEffect();
      AttractPending = false;
      GameOverPending = false;
      AttractLastPlay = millis();
    } else {
      int file = arg1 ? atoi(arg1) : 0;
      int folder = arg2 ? atoi(arg2) : (Mode ? Mode : 1);
      if (file < 1 || file > 255 || folder < 1 || folder > 99) {
        out.println(F("ERR TRACK"));
        return true;
      }
      if (Playing != PK_NONE) StopTrack();
      LastError = 0;
      StartTrack(PK_PREVIEW, (byte)folder, (byte)file);
    }
    out.println(F("OK"));
    return true;
  }
  return false;
}
