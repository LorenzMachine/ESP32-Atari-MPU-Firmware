/**************************************************************************
    SupermanRules.cpp - Atari Superman (1979) rules for the S3 MPU board.

    The rules, point values, coil pulse lengths, lamp timing and
    sound-register sequences follow the original SUPMN_K/M/J ROMs (measured
    by running them in an emulator) and the Superman operation manual,
    chapter 2.

    The game reaches the hardware only through machine:: calls
    (src/machine/Machine.h). Remote commands come from the USB console, the
    J14 UART and the built-in web page, and reply to whichever asked.

    Serial (115200) prints game events, for debugging.
    Music modes (MusicModes.*): the lines marked "MUSIC" are the only
    changes to the game itself. Mode 0 (original) leaves it untouched.

    Released under the GNU General Public License v3.
 **************************************************************************/

#include "Game.h"
#if GAME == GAME_SUPERMAN

#include <Arduino.h>
#include "../machine/Machine.h"
#include "Superman.h"
#include "AttractLampShow.h"
#include "MusicModes.h"
#include "LedPorts.h"
#include "SupermanRules.h"

#define SUPERMAN_VERSION  1

// Coil pulses are whole multiples of 8 ms, as the original timing tables give
// them: round down to that so every pulse length matches
#define SOLENOID_PUSH_MS  8
#define PUSHES_MS(ms)     ((uint16_t)(((ms) / SOLENOID_PUSH_MS) * SOLENOID_PUSH_MS))
#define FIRST_COIL        4
#define LAST_COIL         15


// Machine states (negative = self test)
#define MACHINE_STATE_ATTRACT         0
#define MACHINE_STATE_INIT_GAMEPLAY   1
#define MACHINE_STATE_INIT_NEW_BALL   2
#define MACHINE_STATE_NORMAL_GAMEPLAY 4
#define MACHINE_STATE_COUNTDOWN_BONUS 99
#define MACHINE_STATE_BALL_OVER       100
#define MACHINE_STATE_MATCH_MODE      110
#define MACHINE_STATE_REMOTE_TEST     120   // switch / coil / lamp test from the ESP32 web page
#define MACHINE_STATE_TEST_FIRST      -1
#define MACHINE_STATE_TEST_LAST       -19

int MachineState = MACHINE_STATE_ATTRACT;
boolean MachineStateChanged = true;
unsigned long CurrentTime = 0;

// ---------------------------------------------------------------------
// Settings (from the option switches and EEPROM)
// ---------------------------------------------------------------------
byte MaxCredits = 10;
byte BallsPerGame = 3;
boolean FreePlay = false;
boolean MatchEnabled = true;
byte SpecialAward = 0x00;          // DIP0_SPECIAL_MASK value
byte ExtraBallAward = 0x00;        // DIP1_EXTRA_BALL_MASK value
unsigned long SupermanValue = 50000;
boolean HighScoreEnabled = true;
byte HighScoreReplays = 2;
uint16_t OptionsVersionRead = 0;   // machine::optionsVersion() last applied
static SupermanEventFn EventOut = nullptr;
byte CoinageLeft = 0x02;
byte CoinageRight = 0x02;
unsigned long ReplayLevels[3];
unsigned long HighScore = 0;
byte Credits = 0;

// ---------------------------------------------------------------------
// Game state
// ---------------------------------------------------------------------
byte CurrentNumPlayers = 0;
byte CurrentPlayer = 0;
byte CurrentBallInPlay = 1;
unsigned long CurrentScores[4];
byte LettersMade[4];           // bit 0-4 = S U P E R, bit 5-7 = M A N
byte TopLanesMade[4];          // bit 0-3 = lanes 1-4
byte ExtraBallsPending[4];
byte ReplaysAwarded[4];        // bit n = replay level n reached
unsigned long GameStartTime = 0;
byte CoinsLeftChute = 0;
byte CoinsRightChute = 0;
byte LastMatchValue = 0xFF;    // 0xFF = no match shown
unsigned long AttractStartTime = 0;

// Per ball
byte Bonus = 1;                // 1-29 (thousands)
byte EjectLevel = 0;           // 0 = 5K, 1 = 10K, 2 = extra ball, 3 = special
byte DropTargetsDown = 0;      // bit n = target n+1 counted down
byte DropArrow = 4;            // lit arrow 0-4
signed char DropArrowStep = -1;  // -1 moving left (towards DT1), +1 moving right
unsigned long DropArrowLastMove = 0;
byte DropLitTarget = 0;              // lit target that was hit (for the flash)
unsigned long DropLitFlashStart = 0; // 0 = arrow not flashing
unsigned long DropResetTime = 0;
byte LitThumper = 0xFF;        // index in ThumperOrder, 0xFF = none yet
byte LitSpinner = 0;           // 0 none, 1 left, 2 right
unsigned long UpperRolloverLitUntil = 0;
boolean RightSpecialLit = false;
boolean LeftExtraBallLit = false;
boolean EjectExtraBallCollected = false;
boolean BallScored = false;
boolean Tilted = false;
boolean PlayingExtraBall = false;
boolean EjectKickPending = false;
unsigned long EjectCloseTime = 0;
unsigned long OutholeCloseTime = 0;
unsigned long LastOutholeKick = 0;
unsigned long BallFirstSwitchTime = 0;

// Top thumper rotation order (the lit lamp moves this way on every hit)
const byte ThumperLamp[3] = { LAMP_THUMPER_CENTER_LOWER, LAMP_THUMPER_CENTER_LEFT, LAMP_THUMPER_CENTER_RIGHT };

// Thumpers and slingshots fire straight from the I/O task (core 1)
const machine::AutoFire SolenoidAssociatedSwitches[] = {
  { SW_CENTER_LOWER_THUMPER, SOL_CENTER_LOWER_THUMPER, PUSHES_MS(PULSE_THUMPER_MS + 4) },
  { SW_LOWER_LEFT_THUMPER, SOL_LOWER_LEFT_THUMPER, PUSHES_MS(PULSE_THUMPER_MS + 4) },
  { SW_CENTER_RIGHT_THUMPER, SOL_CENTER_RIGHT_THUMPER, PUSHES_MS(PULSE_THUMPER_MS + 4) },
  { SW_CENTER_LEFT_THUMPER, SOL_CENTER_LEFT_THUMPER, PUSHES_MS(PULSE_THUMPER_MS + 4) },
  { SW_RIGHT_SLINGSHOT, SOL_RIGHT_SLINGSHOT, PUSHES_MS(PULSE_SLING_MS + 4) },
  { SW_LEFT_SLINGSHOT, SOL_LEFT_SLINGSHOT, PUSHES_MS(PULSE_SLING_MS + 4) },
};
#define NUM_SOLENOID_SWITCHES (sizeof(SolenoidAssociatedSwitches) / sizeof(machine::AutoFire))


/**************************************************************************
    Sounds - register sequences captured from the original ROM.
    Every step is 8 ms (four IRQs); sound0 = wave/clock/enable,
    sound1 = volume (low nibble) and pitch preset (high nibble).
 **************************************************************************/
#define S8 8
// 1,000-point tick (also eject, bonus count)
const machine::SoundStep SoundTick[] = {
  {0x5B,0xFB,S8},{0x5B,0xEA,S8},{0x5B,0xD9,S8},{0x5B,0xC8,S8},{0x5B,0xB7,S8},{0x5B,0xA7,S8},{0x5B,0x96,S8},{0x5B,0x86,S8},
  {0x5B,0x76,S8},{0x5B,0x65,S8},{0x5B,0x55,S8},{0x5B,0x45,S8},{0x5B,0x94,S8},{0x5B,0xA4,S8},{0x5B,0xC4,S8},{0x5B,0xB4,S8},
};
// 100-point thump (thumpers, spinners, unlit upper rollover)
const machine::SoundStep SoundThump[] = {
  {0x56,0xDD,S8},{0x56,0xCC,S8},{0x56,0xBB,S8},{0x56,0xAA,S8},{0x56,0x99,S8},{0x56,0x88,S8},
  {0x56,0x77,S8},{0x56,0x66,S8},{0x56,0x55,S8},{0x56,0x44,S8},{0x56,0x33,S8},
};
// 10-point slingshot
const machine::SoundStep SoundSling[] = {
  {0x43,0xFB,S8},{0x43,0xEA,S8},{0x43,0xD9,S8},{0x43,0xC8,S8},{0x43,0xB7,S8},{0x43,0xA7,S8},{0x43,0x96,S8},{0x43,0x86,S8},
  {0x43,0x76,S8},{0x43,0x65,S8},{0x43,0x55,S8},{0x43,0x45,S8},{0x43,0x94,S8},{0x43,0xA4,S8},{0x43,0xC4,S8},{0x43,0xB4,S8},
};
// short 10-point blip (50-point switch plays it five times)
const machine::SoundStep SoundBlip[] = {
  {0x43,0xFB,S8},{0x43,0xEA,S8},{0x43,0xD9,S8},{0x43,0xC8,S8},{0x43,0xB7,S8},{0x43,0xA7,S8},{0x43,0x96,S8},{0x43,0x86,S8},
};
// rising sweep (drop targets, top lanes, outlanes)
const machine::SoundStep SoundRise[] = {
  {0x47,0x44,S8},{0x47,0x55,S8},{0x47,0x66,S8},{0x47,0x77,S8},{0x47,0x88,S8},{0x47,0x99,S8},{0x47,0xAA,S8},
  {0x47,0xBB,S8},{0x47,0xCC,S8},{0x47,0xDD,S8},{0x47,0xEE,S8},{0x47,0xFF,S8},{0x47,0xEE,S8},{0x47,0xDD,S8},
};
// SUPERMAN letter warble (played three times)
const machine::SoundStep SoundLetter[] = {
  {0x44,0x23,S8},{0x44,0x24,S8},{0x44,0x35,S8},{0x44,0x36,S8},{0x44,0x46,S8},{0x44,0x47,S8},{0x44,0x58,S8},
  {0x44,0x59,S8},{0x44,0x7A,S8},{0x44,0x6B,S8},{0x44,0x7C,S8},{0x44,0x7D,S8},{0x44,0x8E,S8},
};
// tilt alarm (played three times)
const machine::SoundStep SoundTilt[] = {
  {0x57,0x04,16},{0x57,0x14,16},{0x57,0x25,16},{0x57,0x35,16},{0x57,0x46,S8},{0x57,0x57,S8},{0x57,0x68,S8},
  {0x57,0x79,S8},{0x57,0x8A,S8},{0x57,0xAB,S8},{0x57,0xCE,S8},{0x57,0xEE,S8},{0x57,0xFE,25},{0x57,0xFC,S8},
  {0x57,0xEA,S8},{0x57,0xD9,S8},{0x57,0xC7,S8},
};

#define SOUND_NONE    0
#define SOUND_TICK    1
#define SOUND_THUMP   2
#define SOUND_SLING   3
#define SOUND_BLIP    4
#define SOUND_RISE    5
#define SOUND_LETTER  6
#define SOUND_TILT    7
#define SOUND_DROP_LIT 8

// Lit drop target (measured from the ROM): a falling sweep, sound0 0xC0 with
// sound1 DD down to 33, played 20 times back to back (~1.8 s), then a short
// trill. Built into RAM on first use rather than written out 233 times.
#define DROP_LIT_SWEEPS 20
const uint8_t DropLitSweep[] = { 0xDD, 0xCC, 0xBB, 0xAA, 0x99, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33 };
const uint8_t DropLitTrill[] = { 0x00, 0x10, 0x10, 0x33, 0x10, 0x44, 0x10, 0x55, 0x10, 0x66, 0x10, 0x77, 0x88 };
#define DROP_LIT_STEPS (DROP_LIT_SWEEPS * sizeof(DropLitSweep) + sizeof(DropLitTrill))
machine::SoundStep SoundDropLit[DROP_LIT_STEPS];
#define DROP_LIT_SOUND_MS   1930   // sweep start to the rise sound in the ROM
#define DROP_LIT_FLASH_MS   1650   // arrow flashes on the hit target, then scans on
#define DROP_LIT_FLASH_HALF 85     // ~85 ms on / 85 ms off

void BuildDropLitSound() {
  if (SoundDropLit[0].ms) return;
  byte n = 0;
  for (byte sweep = 0; sweep < DROP_LIT_SWEEPS; sweep++) {
    for (byte i = 0; i < sizeof(DropLitSweep); i++) SoundDropLit[n++] = { 0xC0, DropLitSweep[i], S8 };
  }
  for (byte i = 0; i < sizeof(DropLitTrill); i++) SoundDropLit[n++] = { 0xC0, DropLitTrill[i], S8 };
}

#define STEPS(a) (sizeof(a) / sizeof(machine::SoundStep))

// Forward declarations (the .ino build generated these automatically)
void PlaySound(byte soundId);
void PlaySoundRepeated(byte soundId, byte times);
void UpdateSoundRepeat();
boolean ScoreQueueEmpty();
void ClearScoreQueue();
void PushScoreEntry(byte units, unsigned short unitValue, byte soundId, byte repeats, unsigned short unitMs);
void QueueSound(byte soundId, byte repeats, unsigned short ms);
void QueuePoints(unsigned long points, byte smallSound = SOUND_SLING);
void CheckReplays(byte player);
void UpdateScoreQueue();
void FlushScoreQueue();
void ReadOptionSwitches();
void LoadSettings();
void AddToAudit(unsigned short eepromAddress, unsigned long amount);
void SetCredits(byte credits);
void UpdateCreditDisplay();
void UpdateCoinLockout();
void AwardReplay();
void AwardExtraBall();
void AwardSpecial();
void CoinsToCredits(byte setting, byte &coins, byte &credits);
void AddCoin(boolean rightChute);
boolean BlinkPhaseOn();
void ShowBonusLamps();
byte BonusMultiplier();
void ShowPlayfieldLamps();
void ShowAttractLetters(unsigned long showTime);
void ResetAttractShow();
void StepAttractShow();
void ShowAttractLamps();
void ShowPlayerScores(boolean flashCurrentPlayer);
void AdvanceBonus(byte steps);
void LetterMade(byte letter);
void DropTargetHit(byte target);
void MoveDropArrow();
void TopThumperHit(byte thumper);
void EjectHoleHit();
void HandleGameplaySwitch(byte switchHit);
int HandleCabinetSwitch(byte switchHit);
boolean AddPlayer();
int RunAttractMode(boolean curStateChanged);
int InitGamePlay();
int InitNewBall();
int ManageGameMode();
int CountdownBonus(boolean curStateChanged);
int BallOver();
int ShowMatchSequence(boolean curStateChanged);
unsigned long ReadAudit(byte step);
int RunSelfTest(int curState, boolean curStateChanged);
void ClearAudits();
void ForgetLastGame();
void PrintHex64(Print &out, unsigned long long bits);
void RemoteSendState(Print &out);
int HandleRemoteLine(char *line, int state, Print &out);
int RunRemoteTest(boolean curStateChanged);

// Sounds that repeat (letter, tilt) restart from the score queue
byte SoundRepeatId = SOUND_NONE;
byte SoundRepeatsLeft = 0;

void PlaySound(byte soundId) {
  switch (soundId) {
    case SOUND_TICK:   machine::playSound(SoundTick, STEPS(SoundTick)); break;
    case SOUND_THUMP:  machine::playSound(SoundThump, STEPS(SoundThump)); break;
    case SOUND_SLING:  machine::playSound(SoundSling, STEPS(SoundSling)); break;
    case SOUND_BLIP:   machine::playSound(SoundBlip, STEPS(SoundBlip)); break;
    case SOUND_RISE:   machine::playSound(SoundRise, STEPS(SoundRise)); break;
    case SOUND_LETTER: machine::playSound(SoundLetter, STEPS(SoundLetter)); break;
    case SOUND_TILT:   machine::playSound(SoundTilt, STEPS(SoundTilt)); break;
    case SOUND_DROP_LIT:
      BuildDropLitSound();
      machine::playSound(SoundDropLit, DROP_LIT_STEPS);
      // The ROM holds the arrow on the hit target and flashes it meanwhile
      DropArrow = DropLitTarget;
      DropLitFlashStart = CurrentTime ? CurrentTime : 1;
      break;
  }
}

// Plays a sound several times back to back (the ROM repeats the letter
// and tilt patterns)
void PlaySoundRepeated(byte soundId, byte times) {
  PlaySound(soundId);
  SoundRepeatId = soundId;
  SoundRepeatsLeft = times - 1;
}

void UpdateSoundRepeat() {
  if (SoundRepeatsLeft && !machine::soundPlaying()) {
    SoundRepeatsLeft--;
    PlaySound(SoundRepeatId);
  }
}


/**************************************************************************
    Score queue

    Like the original, awards count onto the display one unit at a time,
    each unit with its sound: 1,000s tick about every 100 ms, 100s thump,
    10s click. Lead-in sounds (rise, letter) are queued as zero-point
    entries.
 **************************************************************************/
struct ScoreEntry {
  byte player;
  byte units;
  unsigned short unitValue;    // points per unit (10, 100, 1000 or 10000)
  byte soundId;
  byte repeats;                // sound repeats for zero-point entries
  unsigned short unitMs;
};
#define SCORE_QUEUE_SIZE 24
ScoreEntry ScoreQueue[SCORE_QUEUE_SIZE];
byte ScoreQueueFirst = 0;
byte ScoreQueueLast = 0;
unsigned long NextScoreUnitTime = 0;

boolean ScoreQueueEmpty() {
  return ScoreQueueFirst == ScoreQueueLast;
}

void ClearScoreQueue() {
  ScoreQueueFirst = ScoreQueueLast = 0;
}

void PushScoreEntry(byte units, unsigned short unitValue, byte soundId, byte repeats, unsigned short unitMs) {
  byte next = (ScoreQueueLast + 1) % SCORE_QUEUE_SIZE;
  if (next == ScoreQueueFirst) {
    // Queue full: credit the points straight away rather than lose them
    CurrentScores[CurrentPlayer] += (unsigned long)units * unitValue;
    return;
  }
  ScoreEntry &e = ScoreQueue[ScoreQueueLast];
  e.player = CurrentPlayer;
  e.units = units;
  e.unitValue = unitValue;
  e.soundId = soundId;
  e.repeats = repeats;
  e.unitMs = unitMs;
  ScoreQueueLast = next;
}

void QueueSound(byte soundId, byte repeats, unsigned short ms) {
  PushScoreEntry(1, 0, soundId, repeats, ms);
}

// Splits points into display units the way the ROM counts them
void QueuePoints(unsigned long points, byte smallSound) {
  if (points == 0 || Tilted) return;
  BallScored = true;
  if (points >= 10000 && (points % 10000) == 0) {
    PushScoreEntry(points / 10000, 10000, SOUND_TICK, 1, 250);
  } else if ((points % 1000) == 0) {
    PushScoreEntry(points / 1000, 1000, SOUND_TICK, 1, 100);
  } else if ((points % 100) == 0) {
    PushScoreEntry(points / 100, 100, SOUND_THUMP, 1, 100);
  } else {
    PushScoreEntry(points / 10, 10, smallSound, 1, smallSound == SOUND_BLIP ? 70 : 130);
  }
}

void CheckReplays(byte player) {
  for (byte level = 0; level < 3; level++) {
    if (ReplayLevels[level] == 0 || (ReplaysAwarded[player] & (1 << level))) continue;
    if (CurrentScores[player] >= ReplayLevels[level]) {
      ReplaysAwarded[player] |= (1 << level);
      AwardReplay();
    }
  }
}

void UpdateScoreQueue() {
  if (ScoreQueueEmpty() || CurrentTime < NextScoreUnitTime) return;
  ScoreEntry &e = ScoreQueue[ScoreQueueFirst];
  if (e.unitValue) {
    CurrentScores[e.player] += e.unitValue;
    if (CurrentScores[e.player] > machine::kMaxScore) CurrentScores[e.player] = machine::kMaxScore;
    CheckReplays(e.player);
  }
  if (e.repeats > 1) PlaySoundRepeated(e.soundId, e.repeats);
  else PlaySound(e.soundId);
  NextScoreUnitTime = CurrentTime + e.unitMs;
  e.units--;
  if (e.units == 0) ScoreQueueFirst = (ScoreQueueFirst + 1) % SCORE_QUEUE_SIZE;
}

// Credits everything still queued at once (used when a ball ends)
void FlushScoreQueue() {
  while (!ScoreQueueEmpty()) {
    ScoreEntry &e = ScoreQueue[ScoreQueueFirst];
    CurrentScores[e.player] += (unsigned long)e.units * e.unitValue;
    if (CurrentScores[e.player] > machine::kMaxScore) CurrentScores[e.player] = machine::kMaxScore;
    CheckReplays(e.player);
    ScoreQueueFirst = (ScoreQueueFirst + 1) % SCORE_QUEUE_SIZE;
  }
}


/**************************************************************************
    Settings, credits and bookkeeping
 **************************************************************************/

void ReadOptionSwitches() {
  OptionsVersionRead = machine::optionsVersion();
  // machine::optionBank() returns the raw byte as the original CPU read it
  // (0 = switch ON), and the option bits below are defined that way
  byte dip0 = machine::optionBank(0);
  byte dip1 = machine::optionBank(1);
  byte dip2 = machine::optionBank(2);
  byte dip3 = machine::optionBank(3);

  MaxCredits = ((dip0 & DIP0_MAX_CREDITS_MASK) + 1) * 5;
  BallsPerGame = (dip0 & DIP0_FIVE_BALLS) ? 5 : 3;
  FreePlay = (dip0 & DIP0_FREE_PLAY) ? true : false;
  MatchEnabled = (dip0 & DIP0_MATCH_OFF) ? false : true;
  SpecialAward = dip0 & DIP0_SPECIAL_MASK;
  ExtraBallAward = dip1 & DIP1_EXTRA_BALL_MASK;
  SupermanValue = (dip1 & DIP1_SUPERMAN_30K) ? 30000 : 50000;
  CoinageLeft = dip2 & DIP2_COINAGE_MASK;
  CoinageRight = dip3 & DIP3_COINAGE_MASK;
  HighScoreEnabled = (dip2 & DIP2_HSTD_OFF) ? false : true;
  switch (dip3 & DIP3_HSTD_REPLAYS_MASK) {
    case 0xC0: HighScoreReplays = 1; break;
    case 0x80: HighScoreReplays = 3; break;
    default:   HighScoreReplays = 2; break;
  }
}

/**************************************************************************
    Game settings: SW4 and the SET command
    Both change the same stored option banks, so the last change wins. The
    SW4 positions at power-up are ignored (machine:: reports only changes
    made while the machine is on). The game reads the settings when no game
    is running, so a change made mid-game applies from the next game.
      SW4-1  ON = free play            OFF = credits
      SW4-2  ON = 5 balls              OFF = 3 balls
      SW4-3  ON = extra balls awarded  OFF = 30,000 points instead
      SW4-4  ON = match on             OFF = match off
      SW4-5  ON = high score to date   OFF = off
      SW4-6  Wi-Fi on / off: follows the position at all times, power-up
             included (handled by the sketch, never reaches the game)
      SW4-7  unassigned
      SW4-8  any flip resets the high score to date
 **************************************************************************/

void SetOptionBits(byte bank, byte mask, byte value) {
  machine::setOptionBank(bank, (machine::optionBank(bank) & ~mask) | (value & mask));
}

void SetFreePlay(boolean on) { SetOptionBits(0, DIP0_FREE_PLAY, on ? DIP0_FREE_PLAY : 0); }
void SetFiveBalls(boolean on) { SetOptionBits(0, DIP0_FIVE_BALLS, on ? DIP0_FIVE_BALLS : 0); }
void SetExtraBalls(boolean on) { SetOptionBits(1, DIP1_EXTRA_BALL_MASK, on ? 0x00 : 0x60); }
void SetMatch(boolean on) { SetOptionBits(0, DIP0_MATCH_OFF, on ? 0 : DIP0_MATCH_OFF); }
void SetHighScoreToDate(boolean on) { SetOptionBits(2, DIP2_HSTD_OFF, on ? 0 : DIP2_HSTD_OFF); }

// The settings below have no SW4 position. They return false if the value
// isn't one the original option switches had.
void CoinsToCredits(byte setting, byte &coins, byte &credits);

boolean SetMaxCredits(int credits) {                    // 5-40 in fives
  if (credits < 5 || credits > 40 || credits % 5) return false;
  SetOptionBits(0, DIP0_MAX_CREDITS_MASK, credits / 5 - 1);
  return true;
}

const char *const SpecialNames[4] = { "REPLAY", "EXTRABALL", "50000", "60000" };
const byte SpecialBits[4] = { 0x00, 0x10, 0x40, 0x50 };

boolean SetSpecial(const char *name) {
  for (byte count = 0; count < 4; count++) {
    if (strcmp(name, SpecialNames[count])) continue;
    SetOptionBits(0, DIP0_SPECIAL_MASK, SpecialBits[count]);
    return true;
  }
  return false;
}

const char *SpecialName() {
  byte bits = machine::optionBank(0) & DIP0_SPECIAL_MASK;
  for (byte count = 1; count < 4; count++) if (bits == SpecialBits[count]) return SpecialNames[count];
  return SpecialNames[0];
}

boolean SetCoinage(boolean rightChute, const char *text) {   // "coins/credits"
  int wantCoins, wantCredits;
  if (sscanf(text, "%d/%d", &wantCoins, &wantCredits) != 2) return false;
  for (byte setting = 0; setting <= 0x16; setting++) {
    byte coins, credits;
    CoinsToCredits(setting, coins, credits);
    if (coins != wantCoins || credits != wantCredits) continue;
    if (rightChute) SetOptionBits(3, DIP3_COINAGE_MASK, setting);
    else SetOptionBits(2, DIP2_COINAGE_MASK, setting);
    return true;
  }
  return false;
}

boolean SetHighScoreReplays(int replays) {
  if (replays < 1 || replays > 3) return false;
  SetOptionBits(3, DIP3_HSTD_REPLAYS_MASK, replays == 1 ? 0xC0 : replays == 3 ? 0x80 : 0x00);
  return true;
}

void ResetHighScore() {
  HighScore = 0;
  machine::writeU32(EEPROM_HIGH_SCORE, 0);
}

void PrintSettings(Print &out) {
  byte dip0 = machine::optionBank(0);
  byte dip3 = machine::optionBank(3);
  byte coinsLeft, creditsLeft, coinsRight, creditsRight;
  CoinsToCredits(machine::optionBank(2) & DIP2_COINAGE_MASK, coinsLeft, creditsLeft);
  CoinsToCredits(dip3 & DIP3_COINAGE_MASK, coinsRight, creditsRight);
  out.printf("SETTINGS FREEPLAY %d BALLS %d EXTRABALL %d MATCH %d HSTD %d BRIGHT %u"
             " MAXCREDITS %d SPECIAL %s SUPERMAN %s COINLEFT %u/%u COINRIGHT %u/%u HSREPLAYS %d\n",
             (dip0 & DIP0_FREE_PLAY) ? 1 : 0, (dip0 & DIP0_FIVE_BALLS) ? 5 : 3,
             (machine::optionBank(1) & DIP1_EXTRA_BALL_MASK) ? 0 : 1, (dip0 & DIP0_MATCH_OFF) ? 0 : 1,
             (machine::optionBank(2) & DIP2_HSTD_OFF) ? 0 : 1, machine::brightness(),
             ((dip0 & DIP0_MAX_CREDITS_MASK) + 1) * 5, SpecialName(),
             (machine::optionBank(1) & DIP1_SUPERMAN_30K) ? "30000" : "50000",
             coinsLeft, creditsLeft, coinsRight, creditsRight,
             (dip3 & DIP3_HSTD_REPLAYS_MASK) == 0xC0 ? 1 : (dip3 & DIP3_HSTD_REPLAYS_MASK) == 0x80 ? 3 : 2);
}

void OptionMessage(const char *text) {
  char line[48];
  snprintf(line, sizeof(line), "SW4 %s", text);
  Serial.println(line);
  if (EventOut) EventOut(line);
}

// One SW4 change from machine::nextOptionChange()
void ApplyOptionSwitch(byte event) {
  boolean on = (event & machine::kOptionOn) != 0;
  switch (event & 0x0F) {
    case 1: SetFreePlay(on); OptionMessage(on ? "1: free play" : "1: credits"); break;
    case 2: SetFiveBalls(on); OptionMessage(on ? "2: 5 balls" : "2: 3 balls"); break;
    case 3: SetExtraBalls(on); OptionMessage(on ? "3: extra balls" : "3: 30,000 instead of extra balls"); break;
    case 4: SetMatch(on); OptionMessage(on ? "4: match on" : "4: match off"); break;
    case 5: SetHighScoreToDate(on); OptionMessage(on ? "5: high score on" : "5: high score off"); break;
    case 8: ResetHighScore(); OptionMessage("8: high score reset"); break;
    default: OptionMessage(on ? "7: ON (unassigned)" : "7: OFF (unassigned)"); break;
  }
}

// SET name value / SETTINGS, from the console or web page in any state.
// Returns false if the command isn't one of these.
boolean HandleSettingCommand(const char *cmd, const char *arg1, const char *arg2, Print &out) {
  if (!strcmp(cmd, "SETTINGS")) {
    PrintSettings(out);
    return true;
  }
  if (!strcmp(cmd, "RESETHS")) {
    ResetHighScore();
    out.println(F("OK"));
    return true;
  }
  if (strcmp(cmd, "SET")) return false;
  if (!arg1 || !arg2) {
    out.println(F("ERR SET FREEPLAY|BALLS|EXTRABALL|MATCH|HSTD|BRIGHT|MAXCREDITS|SPECIAL|SUPERMAN|COINLEFT|COINRIGHT|HSREPLAYS value"));
    return true;
  }
  int value = atoi(arg2);
  if (!strcmp(arg1, "FREEPLAY")) SetFreePlay(value != 0);
  else if (!strcmp(arg1, "BALLS") && (value == 3 || value == 5)) SetFiveBalls(value == 5);
  else if (!strcmp(arg1, "EXTRABALL")) SetExtraBalls(value != 0);
  else if (!strcmp(arg1, "MATCH")) SetMatch(value != 0);
  else if (!strcmp(arg1, "HSTD")) SetHighScoreToDate(value != 0);
  else if (!strcmp(arg1, "BRIGHT")) machine::setBrightness((uint8_t)constrain(value, 0, 100));
  else if (!strcmp(arg1, "MAXCREDITS") && SetMaxCredits(value)) {}
  else if (!strcmp(arg1, "SPECIAL") && SetSpecial(arg2)) {}
  else if (!strcmp(arg1, "SUPERMAN") && (value == 30000 || value == 50000)) SetOptionBits(1, DIP1_SUPERMAN_30K, value == 30000 ? DIP1_SUPERMAN_30K : 0);
  else if (!strcmp(arg1, "COINLEFT") && SetCoinage(false, arg2)) {}
  else if (!strcmp(arg1, "COINRIGHT") && SetCoinage(true, arg2)) {}
  else if (!strcmp(arg1, "HSREPLAYS") && SetHighScoreReplays(value)) {}
  else {
    out.println(F("ERR SETTING"));
    return true;
  }
  PrintSettings(out);
  return true;
}

void LoadSettings() {
  if (machine::readByte(EEPROM_INITIALIZED) != EEPROM_MAGIC) {
    machine::writeU32(EEPROM_REPLAY_1, DEFAULT_REPLAY_1);
    machine::writeU32(EEPROM_REPLAY_2, DEFAULT_REPLAY_2);
    machine::writeU32(EEPROM_REPLAY_3, DEFAULT_REPLAY_3);
    machine::writeU32(EEPROM_HIGH_SCORE, DEFAULT_HIGH_SCORE);
    machine::writeByte(EEPROM_CREDITS, 0);
    const unsigned short audits[] = { EEPROM_TOTAL_PLAYS, EEPROM_TOTAL_REPLAYS, EEPROM_HIGH_SCORE_BEATEN, EEPROM_LEFT_COINS,
                                      EEPROM_RIGHT_COINS, EEPROM_SPECIALS, EEPROM_EXTRA_BALLS, EEPROM_TILTS, EEPROM_GAME_MINUTES };
    for (byte count = 0; count < sizeof(audits) / sizeof(audits[0]); count++) machine::writeU32(audits[count], 0);
    machine::writeByte(EEPROM_INITIALIZED, EEPROM_MAGIC);
  }
  ReplayLevels[0] = machine::readU32(EEPROM_REPLAY_1);
  ReplayLevels[1] = machine::readU32(EEPROM_REPLAY_2);
  ReplayLevels[2] = machine::readU32(EEPROM_REPLAY_3);
  HighScore = machine::readU32(EEPROM_HIGH_SCORE);
  Credits = machine::readByte(EEPROM_CREDITS);
}

void AddToAudit(unsigned short eepromAddress, unsigned long amount) {
  machine::writeU32(eepromAddress, machine::readU32(eepromAddress) + amount);
}

void SetCredits(byte credits) {
  Credits = credits;
  if (Credits > MaxCredits) Credits = MaxCredits;
  machine::writeByte(EEPROM_CREDITS, Credits);
}

void UpdateCreditDisplay() {
  machine::setCredits(FreePlay ? 1 : Credits, true, true);
}

// Coin lockout coil (SOL1 output 1): energized = coins accepted.
// Rejecting coins on free play matches "no coins are necessary".
byte CoinLockoutState = 0xFF;
void UpdateCoinLockout() {
  // The web test page drives the lockout coil itself
  if (MachineState == MACHINE_STATE_REMOTE_TEST) return;
  byte accept =(MachineState >= 0 && !FreePlay && Credits < MaxCredits) ? 1 : 0;
  if (accept == CoinLockoutState) return;
  CoinLockoutState = accept;
  machine::setCoinLockout(accept);
}

void AwardReplay() {
  SetCredits(Credits + 1);
  AddToAudit(EEPROM_TOTAL_REPLAYS, 1);
  UpdateCreditDisplay();
  QueueSound(SOUND_LETTER, 3, 320);
  Music_Event(MUSIC_EVENT_REPLAY);                                 // MUSIC
  Serial.println(F("Replay"));
}

void AwardExtraBall() {
  if (ExtraBallAward == 0x20) {
    QueuePoints(20000);
  } else if (ExtraBallAward == 0x60) {
    QueuePoints(30000);
  } else {
    if (ExtraBallsPending[CurrentPlayer] == 0) ExtraBallsPending[CurrentPlayer] = 1;
    AddToAudit(EEPROM_EXTRA_BALLS, 1);
    Music_Event(MUSIC_EVENT_EXTRA_BALL);                           // MUSIC
    Serial.println(F("Extra ball"));
  }
}

void AwardSpecial() {
  AddToAudit(EEPROM_SPECIALS, 1);
  Music_Event(MUSIC_EVENT_SPECIAL);                                // MUSIC
  switch (SpecialAward) {
    case 0x10: AwardExtraBall(); break;
    case 0x40: QueuePoints(50000); break;
    case 0x50: QueuePoints(60000); break;
    default:   AwardReplay(); break;
  }
  Serial.println(F("Special"));
}

// Coinage table from the option switch label (coins needed, credits given)
void CoinsToCredits(byte setting, byte &coins, byte &credits) {
  switch (setting) {
    case 0x01: coins = 2; credits = 1; break;
    case 0x03: coins = 2; credits = 3; break;
    case 0x05: coins = 2; credits = 5; break;
    case 0x07: coins = 2; credits = 7; break;
    case 0x09: coins = 2; credits = 9; break;
    case 0x0B: coins = 2; credits = 11; break;
    case 0x0D: coins = 2; credits = 13; break;
    case 0x0F: coins = 2; credits = 15; break;
    case 0x00: coins = 1; credits = 8; break;
    case 0x10: coins = 1; credits = 9; break;
    default:
      coins = 1;
      if (setting >= 0x11 && setting <= 0x16) credits = setting - 0x11 + 10;
      else if ((setting & 1) == 0 && setting >= 0x02 && setting <= 0x0E) credits = setting / 2;
      else credits = 1;
      break;
  }
}

void AddCoin(boolean rightChute) {
  byte coins, credits;
  CoinsToCredits(rightChute ? CoinageRight : CoinageLeft, coins, credits);
  byte &chuteCount = rightChute ? CoinsRightChute : CoinsLeftChute;
  chuteCount++;
  AddToAudit(rightChute ? EEPROM_RIGHT_COINS : EEPROM_LEFT_COINS, 1);
  machine::pulseCoil(rightChute ? SOL_COIN_COUNTER_RIGHT : SOL_COIN_COUNTER_LEFT,
                     PUSHES_MS(PULSE_COUNTER_MS), true);
  if (chuteCount >= coins) {
    chuteCount = 0;
    SetCredits(Credits + credits);
    UpdateCreditDisplay();
  }
}


/**************************************************************************
    Lamps
 **************************************************************************/

// Lamp timing measured from the ROM: blinking lamps are lit ~170 ms of
// every ~248 ms, and the drop target arrow steps every ~605 ms
#define BLINK_PERIOD_MS     248
#define BLINK_ON_MS         170
#define DROP_ARROW_STEP_MS  605

boolean BlinkPhaseOn() {
  return (CurrentTime % BLINK_PERIOD_MS) < BLINK_ON_MS;
}

void ShowBonusLamps() {
  byte units = Bonus % 10;
  for (byte count = 0; count < 9; count++) machine::setLamp(LAMP_BONUS_1K + count, count < units);
  machine::setLamp(LAMP_BONUS_10K, Bonus >= 10 && Bonus < 20);
  machine::setLamp(LAMP_BONUS_20K, Bonus >= 20);
}

byte BonusMultiplier() {
  byte lanes = TopLanesMade[CurrentPlayer];
  if (lanes == 0x0F) return 3;
  if ((lanes & 0x07) == 0x07) return 2;
  return 1;
}

void ShowPlayfieldLamps() {
  ShowBonusLamps();
  byte mult = BonusMultiplier();
  machine::setLamp(LAMP_DOUBLE_BONUS, mult == 2);
  machine::setLamp(LAMP_TRIPLE_BONUS, mult == 3);
  for (byte lane = 0; lane < 4; lane++) machine::setLamp(LAMP_TOP_LANE_1 + lane, TopLanesMade[CurrentPlayer] & (1 << lane));

  // Letters: insert lit when made, target / lane lamp blinks until made
  byte letters = LettersMade[CurrentPlayer];
  for (byte letter = 0; letter < 8; letter++) {
    boolean made = (letters & (1 << letter)) ? true : false;
    machine::setLamp(LAMP_LETTER_S + letter, made);
    machine::setLamp(LAMP_TARGET_S + letter, made || BlinkPhaseOn());
  }

  for (byte target = 0; target < 5; target++) {
    // The ROM lights the arrow even in front of a target that's down
    boolean lit = (target == DropArrow);
    if (lit && DropLitFlashStart) lit = ((CurrentTime - DropLitFlashStart) / DROP_LIT_FLASH_HALF) % 2 == 0;
    machine::setLamp(LAMP_DROP_ARROW_1 + target, lit);
  }

  for (byte thumper = 0; thumper < 3; thumper++) machine::setLamp(ThumperLamp[thumper], thumper == LitThumper);
  machine::setLamp(LAMP_LEFT_SPINNER, LitSpinner == 1);
  machine::setLamp(LAMP_RIGHT_SPINNER, LitSpinner == 2);

  machine::setLamp(LAMP_UPPER_LEFT_ROLLOVER, UpperRolloverLitUntil > CurrentTime);

  machine::setLamp(LAMP_LEFT_OUTLANE_EB, LeftExtraBallLit);
  machine::setLamp(LAMP_RIGHT_OUTLANE_SPECIAL, RightSpecialLit);
  machine::setLamp(LAMP_SHOOT_AGAIN, ExtraBallsPending[CurrentPlayer] || PlayingExtraBall);

  byte level = EjectLevel;
  if (level == 2 && EjectExtraBallCollected) level = 1;
  machine::setLamp(LAMP_EJECT_5K, level == 0);
  machine::setLamp(LAMP_EJECT_10K, level == 1);
  machine::setLamp(LAMP_EJECT_EXTRA_BALL, level == 2);
  machine::setLamp(LAMP_EJECT_SPECIAL, level == 3);

  machine::setLamp(LAMP_TILT, Tilted);
  machine::setLamp(LAMP_BALL_IN_PLAY, 1);
  machine::setLamp(LAMP_GAME_OVER, 0);
  machine::setLamp(LAMP_MATCH, 0);
  machine::setLamp(LAMP_HIGH_SCORE, 0);
}

// Attract mode SUPERMAN letters during show 1: light S to N one per second,
// then switch off N to S twice as fast, then start again. (The original
// uses ~0.82 s per lamp on and ~0.115 s off; this timing was asked for.)
#define ATTRACT_LETTER_ON_MS   1000
#define ATTRACT_LETTER_OFF_MS  500
#define ATTRACT_LETTER_CYCLE_MS (8 * ATTRACT_LETTER_ON_MS + 8 * ATTRACT_LETTER_OFF_MS)

// The letter inserts and their target / lane lamps run the sequence together
void ShowAttractLetters(unsigned long showTime) {
  unsigned long t = showTime % ATTRACT_LETTER_CYCLE_MS;
  byte lit;
  if (t < 8UL * ATTRACT_LETTER_ON_MS) lit = t / ATTRACT_LETTER_ON_MS + 1;
  else lit = 7 - (t - 8UL * ATTRACT_LETTER_ON_MS) / ATTRACT_LETTER_OFF_MS;
  for (byte letter = 0; letter < 8; letter++) {
    machine::setLamp(LAMP_LETTER_S + letter, letter < lit);
    machine::setLamp(LAMP_TARGET_S + letter, letter < lit);
  }
}

// The playfield lamp show is the original ROM's, recorded and played back
// from AttractLampShow.h: show 1 (a three-phase ripple, thumpers circling)
// then show 2 (drop-arrow chase, bonus V wave, rolling blinks), ~42 s.
unsigned short AttractShowPos = 0;          // start of the next event in AttractLampShow
unsigned long AttractShowLastEvent = 0;     // when the previous event was applied
unsigned long AttractShowCycleStart = 0;
byte AttractShowGroups[7];
boolean GamePlayedSincePowerUp = false;

// Restart the show from the beginning of show 1
void ResetAttractShow() {
  AttractShowPos = 0;
  AttractShowLastEvent = CurrentTime;
  AttractShowCycleStart = CurrentTime;
}

// Applies every event that is due. Each event is <delay x10 ms after the
// previous event> <group mask> <one byte per changed lamp group>.
void StepAttractShow() {
  while (true) {
    if (AttractShowPos >= sizeof(AttractLampShow)) {
      AttractShowPos = 0;
      AttractShowCycleStart = AttractShowLastEvent;
    }
    unsigned long when = AttractShowLastEvent + AttractLampShow[AttractShowPos] * 10UL;
    if (CurrentTime < when) return;
    AttractShowLastEvent = when;
    AttractShowPos++;
    byte mask = AttractLampShow[AttractShowPos++];
    for (byte group = 0; group < 7; group++) {
      if (mask & (1 << group)) AttractShowGroups[group] = AttractLampShow[AttractShowPos++];
    }
  }
}

void ShowAttractLamps() {
  StepAttractShow();
  unsigned long showTime = CurrentTime - AttractShowCycleStart;
  boolean inShow1 = showTime < ATTRACT_SHOW_2_START_MS;
  for (byte lamp = 0; lamp < 52; lamp++) {
    if (inShow1 && lamp >= LAMP_LETTER_S && lamp < LAMP_LETTER_S + 16) continue;
    machine::setLamp(lamp, (AttractShowGroups[lamp / 8] >> (lamp % 8)) & 1);
  }
  if (inShow1) ShowAttractLetters(showTime);

  // Back box, as the ROM does it: lamp 62 on and GAME OVER off until the
  // first game; after a game, GAME OVER and MATCH on and lamp 62 off
  machine::setLamp(LAMP_BALL_IN_PLAY, !GamePlayedSincePowerUp);
  machine::setLamp(LAMP_GAME_OVER, GamePlayedSincePowerUp);
  machine::setLamp(LAMP_MATCH, GamePlayedSincePowerUp && LastMatchValue != 0xFF);
  machine::setLamp(LAMP_TILT, 0);
}


/**************************************************************************
    Displays
 **************************************************************************/

void ShowPlayerScores(boolean flashCurrentPlayer) {
  for (byte player = 0; player < machine::kNumPlayerDisplays; player++) {
    if (player >= CurrentNumPlayers) {
      machine::setScoreMask(player, 0);
    } else if (flashCurrentPlayer && player == CurrentPlayer && (CurrentTime % 530) >= 400) {
      // Up player flashes until the ball scores: ~400 ms on, ~130 ms off like the ROM
      machine::setScoreMask(player, 0);
    } else {
      machine::setScore(player, CurrentScores[player], true, 2);
    }
  }
}


/**************************************************************************
    Switch rules (normal gameplay)
 **************************************************************************/

void AdvanceBonus(byte steps) {
  if (Tilted) return;
  Bonus += steps;
  if (Bonus > 29) Bonus = 29;
}

void LetterMade(byte letter) {
  byte &letters = LettersMade[CurrentPlayer];
  if (letters & (1 << letter)) return;
  letters |= (1 << letter);
  if ((letters & 0x1F) == 0x1F) RightSpecialLit = true;     // S-U-P-E-R
  if ((letters & 0xE0) == 0xE0) LeftExtraBallLit = true;    // M-A-N
  if (letters == 0xFF) {
    QueuePoints(SupermanValue);
    Music_Event(MUSIC_EVENT_SUPERMAN);                             // MUSIC
    Serial.println(F("SUPERMAN complete"));
  }
}

void DropTargetHit(byte target) {
  if (DropTargetsDown & (1 << target)) return;
  DropTargetsDown |= (1 << target);
  if (target == DropArrow) {
    // Lit target (measured from the ROM): flashing arrow and falling-sweep
    // sound, then the usual rise and 5,000 instead of 1,000
    DropLitTarget = target;
    QueueSound(SOUND_DROP_LIT, 1, DROP_LIT_SOUND_MS);
    QueueSound(SOUND_RISE, 1, 140);
    QueuePoints(5000);
  } else {
    QueueSound(SOUND_RISE, 1, 140);
    QueuePoints(1000);
  }
  AdvanceBonus(1);
  if (DropTargetsDown == 0x1F) {
    // Bank complete: raise the eject value (5K, 10K, extra ball, special, then 10K)
    EjectLevel = (EjectLevel >= 3) ? 1 : EjectLevel + 1;
    DropResetTime = CurrentTime + 300;
    Music_Event(MUSIC_EVENT_DROP_BANK);                            // MUSIC
    Serial.print(F("Drop bank complete, eject level "));
    Serial.println(EjectLevel);
  }
}

void MoveDropArrow() {
  // Like the ROM: bounces back and forth across all five arrows every
  // ~0.6 s, passing over targets that are already down, so the lit target
  // doesn't get easier to hit as the bank empties
  if (DropLitFlashStart) {
    if ((CurrentTime - DropLitFlashStart) < DROP_LIT_FLASH_MS) return;
    DropLitFlashStart = 0;   // the ROM steps on straight after the flash
  }
  if ((CurrentTime - DropArrowLastMove) < DROP_ARROW_STEP_MS) return;
  DropArrowLastMove = CurrentTime;
  if ((DropArrowStep < 0 && DropArrow == 0) || (DropArrowStep > 0 && DropArrow == 4)) DropArrowStep = -DropArrowStep;
  DropArrow += DropArrowStep;
}

void TopThumperHit(byte thumper) {
  if (LitThumper == 0xFF) {
    // First top thumper hit of the ball lights one at random
    QueuePoints(100);
    LitThumper = random(3);
    return;
  }
  QueuePoints(thumper == LitThumper ? 1000 : 100);
  LitThumper = (LitThumper + 1) % 3;
}

void EjectHoleHit() {
  if (EjectKickPending) return;
  EjectKickPending = true;
  EjectCloseTime = CurrentTime;
  if (Tilted) return;
  switch (EjectLevel) {
    case 0:
      QueuePoints(5000);
      break;
    case 2:
      // Measured from the ROM: 15,000 with the extra ball
      if (!EjectExtraBallCollected) {
        QueuePoints(15000);
        EjectExtraBallCollected = true;
        AwardExtraBall();
      } else {
        QueuePoints(10000);
      }
      break;
    case 3:
      // Measured from the ROM: 5,000 with the special
      QueuePoints(5000);
      AwardSpecial();
      EjectLevel = 1;
      break;
    default:
      QueuePoints(10000);
      break;
  }
}

void HandleGameplaySwitch(byte switchHit) {
  if (Tilted && switchHit != SW_OUTHOLE && switchHit != SW_EJECT_HOLE) return;

  switch (switchHit) {
    case SW_TILT:
      Tilted = true;
      ClearScoreQueue();
      machine::setFlippers(false);
      machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
      PlaySoundRepeated(SOUND_TILT, 3);
      AddToAudit(EEPROM_TILTS, 1);
      Music_Event(MUSIC_EVENT_TILT);                               // MUSIC
      Serial.println(F("Tilt"));
      break;

    case SW_DROP_TARGET_1: case SW_DROP_TARGET_2: case SW_DROP_TARGET_3:
    case SW_DROP_TARGET_4: case SW_DROP_TARGET_5:
      DropTargetHit(switchHit - SW_DROP_TARGET_1);
      break;

    case SW_TOP_LANE_1: case SW_TOP_LANE_2: case SW_TOP_LANE_3: case SW_TOP_LANE_4: {
      byte lane = switchHit - SW_TOP_LANE_1;
      QueueSound(SOUND_RISE, 1, 140);
      QueuePoints((unsigned long)(lane + 1) * 1000);
      AdvanceBonus(lane + 1);
      TopLanesMade[CurrentPlayer] |= (1 << lane);
      break;
    }

    case SW_S_TARGET: case SW_U_TARGET: case SW_P_TARGET: case SW_E_TARGET: case SW_R_TARGET:
      QueueSound(SOUND_LETTER, 3, 320);
      QueuePoints(1000);
      LetterMade(switchHit - SW_S_TARGET);
      break;

    case SW_M_LANE: case SW_A_LANE: case SW_N_LANE:
      QueueSound(SOUND_LETTER, 3, 320);
      QueuePoints(500);
      AdvanceBonus(1);
      LetterMade(5 + (SW_M_LANE - switchHit));
      break;

    case SW_LEFT_OUTLANE:
      QueueSound(SOUND_RISE, 1, 140);
      QueuePoints(2000);
      AdvanceBonus(2);
      if (LeftExtraBallLit && ExtraBallsPending[CurrentPlayer] == 0) AwardExtraBall();
      break;

    case SW_RIGHT_OUTLANE:
      QueueSound(SOUND_RISE, 1, 140);
      QueuePoints(2000);
      AdvanceBonus(2);
      if (RightSpecialLit) {
        RightSpecialLit = false;
        AwardSpecial();
      }
      break;

    case SW_UPPER_LEFT_ROLLOVER:
      if (UpperRolloverLitUntil > CurrentTime) {
        QueuePoints(5000);
        AdvanceBonus(1);
        UpperRolloverLitUntil = 0;
      } else {
        QueuePoints(500);
      }
      break;

    case SW_50_POINT:
      QueuePoints(50, SOUND_BLIP);
      break;

    case SW_CENTER_LOWER_THUMPER: TopThumperHit(0); break;
    case SW_CENTER_LEFT_THUMPER:  TopThumperHit(1); break;
    case SW_CENTER_RIGHT_THUMPER: TopThumperHit(2); break;
    case SW_LOWER_LEFT_THUMPER:   QueuePoints(100); break;

    case SW_RIGHT_SLINGSHOT:
    case SW_LEFT_SLINGSHOT:
      // Either sling alternates the lit spinner, starting with the right one
      QueuePoints(10, SOUND_SLING);
      LitSpinner = (LitSpinner == 2) ? 1 : 2;
      break;

    case SW_LEFT_SPINNER:
      QueuePoints(LitSpinner == 1 ? 1000 : 100);
      UpperRolloverLitUntil = CurrentTime + 4000;
      break;
    case SW_RIGHT_SPINNER:
      QueuePoints(LitSpinner == 2 ? 1000 : 100);
      break;

    case SW_EJECT_HOLE:
      EjectHoleHit();
      break;
  }
}


/**************************************************************************
    Coin / start / test switches (any state)
 **************************************************************************/

// Returns a new machine state, or the current one
int HandleCabinetSwitch(byte switchHit) {
  switch (switchHit) {
    case SW_COIN_RIGHT: AddCoin(true); break;
    case SW_COIN_LEFT:  AddCoin(false); break;
    case SW_COIN_DOOR_TEST:
    case machine::kTestButton:
      return MACHINE_STATE_TEST_FIRST;
  }
  return MachineState;
}

boolean AddPlayer() {
  if (CurrentNumPlayers >= machine::kNumPlayerDisplays) return false;
  if (!FreePlay) {
    if (Credits == 0) return false;
    SetCredits(Credits - 1);
  }
  CurrentScores[CurrentNumPlayers] = 0;
  LettersMade[CurrentNumPlayers] = 0;
  TopLanesMade[CurrentNumPlayers] = 0;
  ExtraBallsPending[CurrentNumPlayers] = 0;
  ReplaysAwarded[CurrentNumPlayers] = 0;
  CurrentNumPlayers++;
  UpdateCreditDisplay();
  machine::pulseCoil(SOL_TOTAL_PLAYS_COUNTER, PUSHES_MS(PULSE_COUNTER_MS), true);
  AddToAudit(EEPROM_TOTAL_PLAYS, 1);
  Serial.print(F("Player "));
  Serial.print(CurrentNumPlayers);
  Serial.println(F(" added"));
  return true;
}


/**************************************************************************
    Attract mode
 **************************************************************************/

int RunAttractMode(boolean curStateChanged) {
  if (curStateChanged) {
    machine::setFlippers(false);
    machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
    machine::allLampsOff();
    AttractStartTime = CurrentTime;
    ResetAttractShow();
    Music_Attract();                                               // MUSIC
    UpdateCreditDisplay();
    if (LastMatchValue != 0xFF) machine::setMatch(LastMatchValue, true, true);
    else machine::setBallInPlay(0, false);
  }

  // Previous scores, alternating with the high score every ~2.1 s like the ROM.
  // The ROM shows the high score on all four displays; here only player 1's
  // display shows it (fewer lit digits = less display buzz in the speaker).
  boolean showHighScore = HighScoreEnabled && HighScore && (((CurrentTime - AttractStartTime) / 2100) % 2);
  for (byte player = 0; player < machine::kNumPlayerDisplays; player++) {
    if (showHighScore) {
      if (player == 0) machine::setScore(player, HighScore, true, 2);
      else machine::setScoreMask(player, 0);
    }
    else if (player < CurrentNumPlayers) machine::setScore(player, CurrentScores[player], true, 2);
    else machine::setScoreMask(player, 0);
  }
  ShowAttractLamps();
  machine::setLamp(LAMP_HIGH_SCORE, showHighScore);

  int returnState = MACHINE_STATE_ATTRACT;
  byte switchHit;
  while ((switchHit = machine::nextSwitch()) != machine::kNoSwitch) {
    if (switchHit == SW_START) {
      if (FreePlay || Credits > 0) returnState = MACHINE_STATE_INIT_GAMEPLAY;
    } else {
      int state = HandleCabinetSwitch(switchHit);
      if (state != MachineState) return state;
    }
  }
  return returnState;
}


/**************************************************************************
    Game start and ball start
 **************************************************************************/

int InitGamePlay() {
  CurrentNumPlayers = 0;
  if (!AddPlayer()) return MACHINE_STATE_ATTRACT;
  CurrentPlayer = 0;
  CurrentBallInPlay = 1;
  LastMatchValue = 0xFF;
  GameStartTime = CurrentTime;
  GamePlayedSincePowerUp = true;
  machine::allLampsOff();
  machine::enableCoils();
  Music_GameStart();                                               // MUSIC
  Serial.println(F("Game start"));
  return MACHINE_STATE_INIT_NEW_BALL;
}

int InitNewBall() {
  // Letters reset once SUPERMAN has been completed
  if (LettersMade[CurrentPlayer] == 0xFF) LettersMade[CurrentPlayer] = 0;

  Bonus = 1;
  EjectLevel = 0;
  EjectExtraBallCollected = false;
  DropTargetsDown = 0;
  DropArrow = 4;
  DropArrowStep = -1;
  DropArrowLastMove = CurrentTime;
  DropLitFlashStart = 0;
  DropResetTime = 0;
  LitThumper = 0xFF;
  LitSpinner = 0;
  UpperRolloverLitUntil = 0;
  RightSpecialLit = (LettersMade[CurrentPlayer] & 0x1F) == 0x1F;
  LeftExtraBallLit = (LettersMade[CurrentPlayer] & 0xE0) == 0xE0;
  BallScored = false;
  Tilted = false;
  EjectKickPending = false;
  OutholeCloseTime = 0;
  ClearScoreQueue();

  // Re-arm the coils if the I/O board's overcurrent sense tripped them
  if (machine::coilsTripped()) machine::enableCoils();
  machine::setFlippers(true);
  machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, NUM_SOLENOID_SWITCHES);
  machine::setBallInPlay(CurrentBallInPlay, true, false);
  UpdateCreditDisplay();

  // Same order as the ROM: reset the drop targets, clear the eject hole,
  // then serve the ball from the outhole
  machine::pulseCoil(SOL_DROP_TARGET_RESET, PUSHES_MS(PULSE_DROP_RESET_MS), true);
  if (machine::switchClosed(SW_EJECT_HOLE)) {
    machine::pulseCoil(SOL_EJECT_HOLE, PUSHES_MS(PULSE_EJECT_MS), true);
  }
  machine::pulseCoil(SOL_OUTHOLE, PUSHES_MS(PULSE_OUTHOLE_MS), true);
  LastOutholeKick = CurrentTime;
  Music_BallStart();                                               // MUSIC

  Serial.print(F("Ball "));
  Serial.print(CurrentBallInPlay);
  Serial.print(F(" player "));
  Serial.println(CurrentPlayer + 1);
  return MACHINE_STATE_NORMAL_GAMEPLAY;
}


/**************************************************************************
    Normal gameplay
 **************************************************************************/

int ManageGameMode() {
  int returnState = MACHINE_STATE_NORMAL_GAMEPLAY;

  UpdateScoreQueue();
  // On tilt the ROM freezes every lamp where it is, lighting only TILT
  if (!Tilted) MoveDropArrow();

  // Ball still in the outhole after the serve: kick again. Not after a
  // tilt: the ROM counts a tilted ball as lost even if it never scored
  if (machine::switchClosed(SW_OUTHOLE) && !BallScored && !Tilted && (CurrentTime - LastOutholeKick) > 1500) {
    machine::pulseCoil(SOL_OUTHOLE, PUSHES_MS(PULSE_OUTHOLE_MS), true);
    LastOutholeKick = CurrentTime;
    OutholeCloseTime = 0;
  }

  if (DropResetTime && CurrentTime >= DropResetTime) {
    DropResetTime = 0;
    machine::pulseCoil(SOL_DROP_TARGET_RESET, PUSHES_MS(PULSE_DROP_RESET_MS), true);
    DropTargetsDown = 0;
  }

  // Eject: kick once its award has counted (the ROM waits ~1.2 s)
  if (EjectKickPending && ScoreQueueEmpty() && (CurrentTime - EjectCloseTime) > 1200) {
    machine::pulseCoil(SOL_EJECT_HOLE, PUSHES_MS(PULSE_EJECT_MS), true);
    EjectKickPending = false;
  }

  byte switchHit;
  while ((switchHit = machine::nextSwitch()) != machine::kNoSwitch) {
    if (switchHit == SW_START) {
      if (CurrentBallInPlay == 1) AddPlayer();
      continue;
    }
    if (switchHit == SW_OUTHOLE) {
      OutholeCloseTime = CurrentTime;
      continue;
    }
    if (switchHit == SW_COIN_RIGHT || switchHit == SW_COIN_LEFT || switchHit == SW_COIN_DOOR_TEST || switchHit == machine::kTestButton) {
      int state = HandleCabinetSwitch(switchHit);
      if (state != MachineState) return state;
      continue;
    }
    HandleGameplaySwitch(switchHit);
  }

  // Ball drained: outhole closed for half a second
  if (OutholeCloseTime && machine::switchClosed(SW_OUTHOLE)) {
    if ((CurrentTime - OutholeCloseTime) > 500 && (CurrentTime - LastOutholeKick) > 1000) {
      OutholeCloseTime = 0;
      returnState = MACHINE_STATE_COUNTDOWN_BONUS;
    }
  } else if (!machine::switchClosed(SW_OUTHOLE)) {
    OutholeCloseTime = 0;
  }

  if (Tilted) machine::setLamp(LAMP_TILT, 1);
  else ShowPlayfieldLamps();
  ShowPlayerScores(!BallScored);
  return returnState;
}


/**************************************************************************
    End of ball: bonus count, extra ball, next player
 **************************************************************************/

unsigned long BonusStepTime = 0;
byte BonusCountMultiplier = 1;

int CountdownBonus(boolean curStateChanged) {
  if (curStateChanged) {
    FlushScoreQueue();
    machine::setFlippers(false);
    machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
    BonusCountMultiplier = BonusMultiplier();
    BonusStepTime = CurrentTime + 300;
    if (Tilted) Bonus = 0;
  }

  if (CurrentTime >= BonusStepTime) {
    if (Bonus == 0) return MACHINE_STATE_BALL_OVER;
    Bonus--;
    CurrentScores[CurrentPlayer] += 1000UL * BonusCountMultiplier;
    if (CurrentScores[CurrentPlayer] > machine::kMaxScore) CurrentScores[CurrentPlayer] = machine::kMaxScore;
    CheckReplays(CurrentPlayer);
    PlaySound(SOUND_TICK);
    BonusStepTime = CurrentTime + 125UL * BonusCountMultiplier;
  }

  ShowBonusLamps();
  ShowPlayerScores(false);
  return MACHINE_STATE_COUNTDOWN_BONUS;
}

int BallOver() {
  // A collected multiplier clears the top lanes; otherwise they carry over
  if (!Tilted && BonusCountMultiplier > 1) TopLanesMade[CurrentPlayer] = 0;
  PlayingExtraBall = false;

  if (!BallScored && !Tilted) {
    // Nothing scored: the ROM serves the same ball again
    Serial.println(F("No score - ball served again"));
    return MACHINE_STATE_INIT_NEW_BALL;
  }

  if (ExtraBallsPending[CurrentPlayer]) {
    ExtraBallsPending[CurrentPlayer]--;
    PlayingExtraBall = true;
    Music_Event(MUSIC_EVENT_SHOOT_AGAIN);                          // MUSIC
    Serial.println(F("Shoot again"));
    return MACHINE_STATE_INIT_NEW_BALL;
  }

  CurrentPlayer++;
  if (CurrentPlayer >= CurrentNumPlayers) {
    CurrentPlayer = 0;
    CurrentBallInPlay++;
  }
  if (CurrentBallInPlay > BallsPerGame) return MACHINE_STATE_MATCH_MODE;
  return MACHINE_STATE_INIT_NEW_BALL;
}


/**************************************************************************
    Game over: high score, match
 **************************************************************************/

unsigned long MatchStartTime = 0;

int ShowMatchSequence(boolean curStateChanged) {
  if (curStateChanged) {
    MatchStartTime = CurrentTime;
    machine::setFlippers(false);
    machine::allLampsOff();
    machine::setLamp(LAMP_GAME_OVER, 1);
    Music_GameOver();                                              // MUSIC
    AddToAudit(EEPROM_GAME_MINUTES, (CurrentTime - GameStartTime) / 60000UL);

    // High score to date
    if (HighScoreEnabled) {
      unsigned long best = 0;
      for (byte player = 0; player < CurrentNumPlayers; player++) {
        if (CurrentScores[player] > best) best = CurrentScores[player];
      }
      if (best > HighScore) {
        HighScore = best;
        machine::writeU32(EEPROM_HIGH_SCORE, HighScore);
        AddToAudit(EEPROM_HIGH_SCORE_BEATEN, 1);
        Music_Event(MUSIC_EVENT_HIGH_SCORE);                       // MUSIC
        for (byte count = 0; count < HighScoreReplays; count++) AwardReplay();
        Serial.println(F("New high score"));
      }
    }

    LastMatchValue = 0xFF;
    if (MatchEnabled) {
      LastMatchValue = random(10) * 10;
      machine::setMatch(LastMatchValue, true, true);
      machine::setLamp(LAMP_MATCH, 1);
      for (byte player = 0; player < CurrentNumPlayers; player++) {
        if ((CurrentScores[player] % 100) == LastMatchValue) {
          Music_Event(MUSIC_EVENT_MATCH);                          // MUSIC
          AwardReplay();
        }
      }
    }
  }

  UpdateScoreQueue();
  ShowPlayerScores(false);
  UpdateCreditDisplay();
  if ((CurrentTime - MatchStartTime) > 3000 && ScoreQueueEmpty()) return MACHINE_STATE_ATTRACT;
  return MACHINE_STATE_MATCH_MODE;
}


/**************************************************************************
    Self test (manual table 1-1). TEST or the coin door switch advances;
    START acts within a step. The step number shows in the match/ball
    display.
      1 display   2 solenoids   3 lamps + switches   4 sequential lamps
      5-15 audits (player 1 display)
      16-18 replay levels, 19 high score: START +5,000, right coin = 0
 **************************************************************************/

unsigned long TestStepTime = 0;
byte TestIndex = 0;
boolean TestToggle = false;

const unsigned short AuditAddress[] = {
  EEPROM_CREDITS, EEPROM_LEFT_COINS, EEPROM_RIGHT_COINS, 0xFFFF, EEPROM_TOTAL_PLAYS, EEPROM_TOTAL_REPLAYS,
  EEPROM_GAME_MINUTES, EEPROM_SPECIALS, EEPROM_EXTRA_BALLS, EEPROM_TILTS, 0xFFFE,
};

unsigned long ReadAudit(byte step) {
  unsigned short address = AuditAddress[step - 5];
  if (address == EEPROM_CREDITS) return Credits;
  if (address == 0xFFFF) return machine::readU32(EEPROM_LEFT_COINS) + machine::readU32(EEPROM_RIGHT_COINS);
  if (address == 0xFFFE) return 0;   // battery backup errors: flash settings have none
  return machine::readU32(address);
}

int RunSelfTest(int curState, boolean curStateChanged) {
  byte step = -curState;
  if (curStateChanged) {
    TestStepTime = CurrentTime;
    TestIndex = 0;
    TestToggle = true;
    machine::setFlippers(false);
    machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
    machine::allLampsOff();
    machine::blankAllDisplays();
    machine::setCoinLockout(false);
    CoinLockoutState = 0;
    machine::setMatch(step, true, true);
    Music_Off();                                                   // MUSIC
    if (step == 2) machine::enableCoils();
    if (step == 3) for (byte lamp = 0; lamp < machine::kNumLamps; lamp++) machine::setLamp(lamp, 1);
  }

  boolean startHit = false;
  int returnState = curState;
  byte switchHit;
  while ((switchHit = machine::nextSwitch()) != machine::kNoSwitch) {
    if (switchHit == SW_COIN_DOOR_TEST || switchHit == machine::kTestButton) {
      returnState = (curState == MACHINE_STATE_TEST_LAST) ? MACHINE_STATE_ATTRACT : curState - 1;
    } else if (switchHit == SW_START) {
      startHit = true;
    } else if (step == 3) {
      // Lamp & switch test: show the switch number and "oink"
      machine::setCredits(switchHit, true, true);
      PlaySound(SOUND_THUMP);
    } else if (step >= 16 && switchHit == SW_COIN_RIGHT) {
      unsigned short address = (step == 19) ? EEPROM_HIGH_SCORE : EEPROM_REPLAY_1 + 4 * (step - 16);
      machine::writeU32(address, 0);
    }
  }

  switch (step) {
    case 1:
      // All digits count 0-9 together
      if ((CurrentTime - TestStepTime) > 400) {
        TestStepTime = CurrentTime;
        TestIndex = (TestIndex + 1) % 16;
        for (byte row = 1; row <= 6; row++) {
          for (byte digit = 0; digit < machine::kDigits; digit++) {
            machine::setDigit(row, digit, TestIndex < 10 ? TestIndex : 0x0F);
          }
        }
        machine::setMatch(step, true, true);
      }
      if (startHit) TestIndex = 0;
      break;
    case 2:
      // Fires one coil about once a second; START moves to the next.
      // Starts at the outhole kicker like the ROM.
      if (curStateChanged) TestIndex = SOL_OUTHOLE;
      if (startHit) TestIndex = (TestIndex >= SOL_OUTHOLE) ? FIRST_COIL : TestIndex + 1;
      if ((CurrentTime - TestStepTime) > 1000) {
        TestStepTime = CurrentTime;
        machine::pulseCoilNow(TestIndex, 40);
      }
      machine::setCredits(TestIndex, true, true);
      break;
    case 3:
      if (startHit) {
        TestToggle = !TestToggle;
        for (byte lamp = 0; lamp < machine::kNumLamps; lamp++) machine::setLamp(lamp, TestToggle);
      }
      break;
    case 4:
      if ((CurrentTime - TestStepTime) > 1000) {
        TestStepTime = CurrentTime;
        machine::allLampsOff();
        machine::setLamp(TestIndex, 1);
        machine::setCredits(TestIndex, true, true);
        TestIndex = (TestIndex + 1) % machine::kNumLamps;
      }
      break;
    default:
      if (step <= 15) {
        machine::setScore(0, ReadAudit(step), true, 1);
      } else {
        unsigned short address = (step == 19) ? EEPROM_HIGH_SCORE : EEPROM_REPLAY_1 + 4 * (step - 16);
        unsigned long value = machine::readU32(address);
        if (startHit) {
          value = (value + 5000) % 1000000UL;
          machine::writeU32(address, value);
        }
        machine::setScore(0, value, true, 1);
      }
      break;
  }

  if (returnState == MACHINE_STATE_ATTRACT) {
    // Leaving test: pick up the new settings
    LoadSettings();
    CurrentNumPlayers = 0;
    LastMatchValue = 0xFF;
  }
  return returnState;
}


/**************************************************************************
    Remote test (USB console, J14 UART and the built-in web page)

    A line protocol; every command gets a one-line reply to the source that
    sent it.

      HELLO            -> READY SUPERMAN <version>
      STATE            -> STATE <mode> <lamps> <switches> <flags>
                          mode A attract, G game, T self test, R remote test
                          lamps / switches: 16 hex digits, bit n = number n
                          flags: bit 0 flipper relay, 1 coin lockout, 2 coils armed
      TEST 1 / TEST 0  -> enter / leave remote test (only from attract or
                          self test, never during a game)
      LAMP <n> <0|1>, LAMPS <0|1>
      COIL <n> <ms>    -> pulse coil 4-15, 10-100 ms, one every 200 ms
      FLIP <0|1>, LOCKOUT <0|1>
      DISP <row 1-6> <6 chars>  digits, '-' = blank digit (leftmost first)
      DISPALL <0-9|->           every digit of every display
      AUDITS           -> AUDITS <credits> <left coins> <right coins> <total
                          plays> <total replays> <game minutes> <specials>
                          <extra balls> <tilts> <high score beaten>
                          <high score> <replay 1> <replay 2> <replay 3>
                          (any mode, read only)
      RESETHS          high score to date -> 0 (any state)
      SETTINGS         -> SETTINGS FREEPLAY <0|1> BALLS <3|5> EXTRABALL <0|1>
                          MATCH <0|1> HSTD <0|1> BRIGHT <5-85> (any state)
                          MAXCREDITS <5-40> SPECIAL <REPLAY|EXTRABALL|
                          50000|60000> SUPERMAN <30000|50000>
                          COINLEFT <coins/credits>
                          COINRIGHT <coins/credits> HSREPLAYS <1-3>
      SET <name> <value>  change one of those (any state; game settings
                          apply from the next game, BRIGHT at once)
      CLEARAUDITS      audit counters -> 0 (credits, replay levels and
                       high score kept)
      CLEARSETTINGS    everything the game keeps in flash back to the
                       defaults (credits 0, audits 0, default replay levels
                       and high score), last game's scores forgotten.
      CLEARBOARDRAM    -> ERR NO BOARD RAM (this board has no 5101 battery RAM)
      MUSIC, MODE, MUSICVOL, SOUNDLEVEL, ATTRACTREPEAT, PLAY, STOPMUSIC
                       music modes, any state (see MusicModes.cpp)
      LEDS, LEDCOUNT, LEDMODE, LEDBRIGHT, LEDCOLOR
                       WS2812 ports, any state (see LedPorts.cpp)
    In remote test every switch closure is sent unasked as "SW <n>"
    through the event callback. Remote test ends after 30 s of silence.
 **************************************************************************/
#define REMOTE_TIMEOUT_MS     30000
#define REMOTE_COIL_MAX_MS    100
#define REMOTE_COIL_GAP_MS    200

unsigned long RemoteLastContact = 0;
unsigned long RemoteLastCoil = 0;

void ClearAudits() {
  const unsigned short audits[] = { EEPROM_TOTAL_PLAYS, EEPROM_TOTAL_REPLAYS, EEPROM_HIGH_SCORE_BEATEN, EEPROM_LEFT_COINS,
                                    EEPROM_RIGHT_COINS, EEPROM_SPECIALS, EEPROM_EXTRA_BALLS, EEPROM_TILTS, EEPROM_GAME_MINUTES };
  for (byte count = 0; count < sizeof(audits) / sizeof(audits[0]); count++) machine::writeU32(audits[count], 0);
}

// Last game's scores shown in attract
void ForgetLastGame() {
  for (byte player = 0; player < 4; player++) CurrentScores[player] = 0;
  CurrentNumPlayers = 0;
  LastMatchValue = 0xFF;
}

void PrintHex64(Print &out, unsigned long long bits) {
  for (int nibble = 15; nibble >= 0; nibble--) {
    out.print("0123456789ABCDEF"[(bits >> (nibble * 4)) & 0x0F]);
  }
}

void RemoteSendState(Print &out) {
  unsigned long long lamps = 0, switches = 0;
  for (byte n = 0; n < 64; n++) {
    if (machine::lamp(n)) lamps |= (1ULL << n);
    if (machine::switchClosed(n)) switches |= (1ULL << n);
  }
  char mode = 'G';
  if (MachineState == MACHINE_STATE_ATTRACT) mode = 'A';
  else if (MachineState < 0) mode = 'T';
  else if (MachineState == MACHINE_STATE_REMOTE_TEST) mode = 'R';
  byte flags = (machine::flippersEnabled() ? 1 : 0) |
               (machine::aux(1) ? 2 : 0) |
               (machine::coilsArmed() ? 4 : 0);
  out.print(F("STATE "));
  out.print(mode);
  out.print(' ');
  PrintHex64(out, lamps);
  out.print(' ');
  PrintHex64(out, switches);
  out.print(' ');
  out.println(flags);
}

// Handles one command line; returns the (possibly new) machine state
int HandleRemoteLine(char *line, int state, Print &out) {
  char *cmd = strtok(line, " ");
  if (cmd == NULL) return state;
  char *arg1 = strtok(NULL, " ");
  char *arg2 = strtok(NULL, " ");
  if (Leds_HandleFeed(cmd, arg1)) return state;                   // LEDS (no reply, not contact)
  RemoteLastContact = CurrentTime;

  if (!strcmp(cmd, "HELLO")) {
    out.print(F("READY SUPERMAN "));
    out.println(SUPERMAN_VERSION);
    return state;
  }
  if (!strcmp(cmd, "STATE")) {
    RemoteSendState(out);
    return state;
  }
  if (!strcmp(cmd, "AUDITS")) {
    const unsigned short audits[] = { EEPROM_LEFT_COINS, EEPROM_RIGHT_COINS, EEPROM_TOTAL_PLAYS, EEPROM_TOTAL_REPLAYS,
                                      EEPROM_GAME_MINUTES, EEPROM_SPECIALS, EEPROM_EXTRA_BALLS, EEPROM_TILTS,
                                      EEPROM_HIGH_SCORE_BEATEN, EEPROM_HIGH_SCORE, EEPROM_REPLAY_1, EEPROM_REPLAY_2,
                                      EEPROM_REPLAY_3 };
    out.print(F("AUDITS "));
    out.print(Credits);
    for (byte count = 0; count < sizeof(audits) / sizeof(audits[0]); count++) {
      out.print(' ');
      out.print(machine::readU32(audits[count]));
    }
    out.println();
    return state;
  }
  if (HandleSettingCommand(cmd, arg1, arg2, out)) return state;
  // MUSIC: mode / music commands work in any state
  boolean gameRunning = (state >= 0 && state != MACHINE_STATE_ATTRACT && state != MACHINE_STATE_REMOTE_TEST);
  if (Music_HandleCommand(cmd, arg1, arg2, out, gameRunning)) return state;
  if (Leds_HandleCommand(cmd, arg1, arg2, out)) return state;      // LEDS
  if (!strcmp(cmd, "TEST") && arg1) {
    if (atoi(arg1)) {
      if (state == MACHINE_STATE_ATTRACT || state < 0 || state == MACHINE_STATE_REMOTE_TEST) {
        out.println(F("OK"));
        return MACHINE_STATE_REMOTE_TEST;
      }
      out.println(F("ERR GAME IN PROGRESS"));
      return state;
    }
    out.println(F("OK"));
    return (state == MACHINE_STATE_REMOTE_TEST) ? MACHINE_STATE_ATTRACT : state;
  }

  if (state != MACHINE_STATE_REMOTE_TEST) {
    out.println(F("ERR NOT IN TEST"));
    return state;
  }

  if (!strcmp(cmd, "LAMP") && arg1 && arg2) {
    machine::setLamp(atoi(arg1), atoi(arg2) ? 1 : 0);
  } else if (!strcmp(cmd, "LAMPS") && arg1) {
    for (byte lamp = 0; lamp < machine::kNumLamps; lamp++) machine::setLamp(lamp, atoi(arg1) ? 1 : 0);
  } else if (!strcmp(cmd, "COIL") && arg1 && arg2) {
    int coil = atoi(arg1);
    int ms = atoi(arg2);
    if (coil < FIRST_COIL || coil > LAST_COIL) {
      out.println(F("ERR COIL"));
      return state;
    }
    if ((CurrentTime - RemoteLastCoil) < REMOTE_COIL_GAP_MS) {
      out.println(F("ERR TOO FAST"));
      return state;
    }
    if (ms < 10) ms = 10;
    if (ms > REMOTE_COIL_MAX_MS) ms = REMOTE_COIL_MAX_MS;
    RemoteLastCoil = CurrentTime;
    machine::pulseCoilNow(coil, ms);
  } else if (!strcmp(cmd, "FLIP") && arg1) {
    machine::setFlippers(atoi(arg1) != 0);
  } else if (!strcmp(cmd, "LOCKOUT") && arg1) {
    machine::setCoinLockout(atoi(arg1) != 0);
  } else if (!strcmp(cmd, "DISP") && arg1 && arg2) {
    byte row = atoi(arg1);
    if (row < 1 || row > 6) {
      out.println(F("ERR ROW"));
      return state;
    }
    for (byte digit = 0; digit < machine::kDigits; digit++) {
      char c = arg2[digit];
      if (c == 0) break;
      machine::setDigit(row, digit, (c >= '0' && c <= '9') ? c - '0' : 0x0F);
    }
  } else if (!strcmp(cmd, "DISPALL") && arg1) {
    char c = arg1[0];
    for (byte row = 1; row <= 6; row++) {
      for (byte digit = 0; digit < machine::kDigits; digit++) {
        machine::setDigit(row, digit, (c >= '0' && c <= '9') ? c - '0' : 0x0F);
      }
    }
  } else if (!strcmp(cmd, "CLEARAUDITS")) {
    ClearAudits();
    Serial.println(F("Audits cleared"));
  } else if (!strcmp(cmd, "CLEARSETTINGS")) {
    machine::writeByte(EEPROM_INITIALIZED, 0);
    LoadSettings();               // writes the defaults again
    ForgetLastGame();
    Serial.println(F("Game memory cleared"));
  } else if (!strcmp(cmd, "CLEARBOARDRAM")) {
    out.println(F("ERR NO BOARD RAM"));
    return state;
  } else {
    out.println(F("ERR UNKNOWN"));
    return state;
  }
  out.println(F("OK"));
  return state;
}

int RunRemoteTest(boolean curStateChanged) {
  if (curStateChanged) {
    machine::setFlippers(false);
    machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
    machine::allLampsOff();
    machine::blankAllDisplays();
    machine::setCoinLockout(false);
    CoinLockoutState = 0xFF;
    if (!machine::coilsArmed()) machine::enableCoils();
    RemoteLastContact = CurrentTime;
    Music_Off();                                                   // MUSIC
    Serial.println(F("Remote test"));
  }

  byte switchHit;
  while ((switchHit = machine::nextSwitch()) != machine::kNoSwitch) {
    char line[12];
    snprintf(line, sizeof(line), "SW %u", switchHit);
    if (EventOut) EventOut(line);
  }

  if ((CurrentTime - RemoteLastContact) > REMOTE_TIMEOUT_MS) {
    Serial.println(F("Remote test timed out"));
    return MACHINE_STATE_ATTRACT;
  }
  return MACHINE_STATE_REMOTE_TEST;
}


/**************************************************************************
    Entry points (called from Superman_S3MPU.ino)
 **************************************************************************/

void Superman_Setup(SupermanEventFn eventOut) {
  EventOut = eventOut;
  Serial.print(F("Superman S3 MPU v"));
  Serial.println(SUPERMAN_VERSION);

  ReadOptionSwitches();
  LoadSettings();
  machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
  machine::enableCoils();
  Music_Begin();                                                   // MUSIC
  Leds_Begin();                                                    // LEDS
  MachineState = MACHINE_STATE_ATTRACT;
  MachineStateChanged = true;
}

void Superman_Loop() {
  CurrentTime = millis();
  int newState = MachineState;

  if (MachineState < 0) {
    newState = RunSelfTest(MachineState, MachineStateChanged);
  } else if (MachineState == MACHINE_STATE_ATTRACT) {
    newState = RunAttractMode(MachineStateChanged);
  } else if (MachineState == MACHINE_STATE_INIT_GAMEPLAY) {
    newState = InitGamePlay();
  } else if (MachineState == MACHINE_STATE_INIT_NEW_BALL) {
    newState = InitNewBall();
  } else if (MachineState == MACHINE_STATE_NORMAL_GAMEPLAY) {
    newState = ManageGameMode();
  } else if (MachineState == MACHINE_STATE_COUNTDOWN_BONUS) {
    newState = CountdownBonus(MachineStateChanged);
  } else if (MachineState == MACHINE_STATE_BALL_OVER) {
    newState = BallOver();
  } else if (MachineState == MACHINE_STATE_MATCH_MODE) {
    newState = ShowMatchSequence(MachineStateChanged);
  } else if (MachineState == MACHINE_STATE_REMOTE_TEST) {
    newState = RunRemoteTest(MachineStateChanged);
  }

  MachineStateChanged = (newState != MachineState);
  MachineState = newState;

  // Settings: SW4 flips while the machine is on, and changes from SET /
  // OPTx, take effect whenever no game is running
  byte optionEvent;
  while ((optionEvent = machine::nextOptionChange()) != machine::kNoOptionChange) ApplyOptionSwitch(optionEvent);
  if (machine::optionsVersion() != OptionsVersionRead && !Superman_GameRunning()) {
    ReadOptionSwitches();
    if (MachineState == MACHINE_STATE_ATTRACT) UpdateCreditDisplay();
  }

  UpdateSoundRepeat();
  UpdateCoinLockout();
  Music_Update(CurrentTime);                                       // MUSIC
  Leds_Update(CurrentTime);                                        // LEDS
}

// The console / web page can ask to enter or leave remote test between
// states, as the ESP32 link did from loop()
void Superman_Command(char *line, Print &out) {
  CurrentTime = millis();
  int newState = HandleRemoteLine(line, MachineState, out);
  if (newState != MachineState) {
    MachineStateChanged = true;
    MachineState = newState;
  }
}

bool Superman_GameRunning() {
  return MachineState >= 0 && MachineState != MACHINE_STATE_ATTRACT && MachineState != MACHINE_STATE_REMOTE_TEST;
}

void Superman_PlaySound(uint8_t number) { PlaySound(number); }

#endif  // GAME == GAME_SUPERMAN
