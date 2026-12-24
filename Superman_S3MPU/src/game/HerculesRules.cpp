/**************************************************************************
    HerculesRules.cpp - Atari Hercules (1979) rules for the S3 MPU board.

    The rules, point values, coil pulses, timing and sounds follow the
    original ROM set (herc_k with the Atari M/J system ROMs): the logic was
    read from the game code and checked by playing the same shots on this
    file and on the ROMs in an emulator (../../../test/hercules).

    The original runs its rules as many small jobs side by side, each able
    to pause (light shows, the bonus count, lockouts). This file does the
    same with a small cooperative task engine: a task is a function that
    can DELAY, WAIT_UNTIL or CALL another task, and loop() is never held up.

    The game reaches the hardware only through machine:: calls. Coins,
    credits, self test and remote test are the same as SupermanRules.cpp,
    so the phone page and app work unchanged.

    Released under the GNU General Public License v3.
 **************************************************************************/
#include "Game.h"
#if GAME == GAME_HERCULES

#include <Arduino.h>
#include "../machine/Machine.h"
#include "Hercules.h"
#include "HerculesSounds.h"
#include "MusicModes.h"
#include "LedPorts.h"
#include "HerculesRules.h"

#define HERCULES_VERSION  1

#define FIRST_COIL        4
#define LAST_COIL         15

// Machine states (negative = self test)
#define MACHINE_STATE_ATTRACT         0
#define MACHINE_STATE_INIT_GAMEPLAY   1
#define MACHINE_STATE_INIT_NEW_BALL   2
#define MACHINE_STATE_NORMAL_GAMEPLAY 4
#define MACHINE_STATE_BALL_OVER       100
#define MACHINE_STATE_MATCH_MODE      110
#define MACHINE_STATE_REMOTE_TEST     120
#define MACHINE_STATE_TEST_FIRST      -1
#define MACHINE_STATE_TEST_LAST       -19

// The shared music / LED events, under their Hercules meaning
#define MUSIC_EVENT_PATH          MUSIC_EVENT_SUPERMAN    // file 011
#define MUSIC_EVENT_DOUBLE_BONUS  MUSIC_EVENT_DROP_BANK   // file 017

int MachineState = MACHINE_STATE_ATTRACT;
boolean MachineStateChanged = true;
unsigned long CurrentTime = 0;

// ---------------------------------------------------------------------
// Settings (from the option banks and settings memory)
// ---------------------------------------------------------------------
byte MaxCredits = 10;
byte BallsPerGame = 3;
boolean FreePlay = false;
boolean MatchEnabled = true;
byte SpecialAward = 0x00;            // DIP0_SPECIAL_MASK value
byte ExtraBallAward = 0x00;          // DIP1_EXTRA_BALL_MASK value
boolean LevelsGiveExtraBall = false;
boolean InlanesReset = false;
boolean LanesAdvanceOnce = false;
boolean OneSideLit = false;
boolean LanesNeverLit = false;
boolean RowsReset = false;
boolean HighScoreEnabled = true;
byte HighScoreReplays = 2;
uint16_t OptionsVersionRead = 0;     // machine::optionsVersion() last applied
static HerculesEventFn EventOut = nullptr;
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
byte ReplaysAwarded[4];              // bit n = replay level n reached
unsigned long GameStartTime = 0;
byte CoinsLeftChute = 0;
byte CoinsRightChute = 0;
byte LastMatchValue = 0xFF;          // 0xFF = no match shown
unsigned long AttractStartTime = 0;
boolean GamePlayedSincePowerUp = false;

// Everything a player keeps from ball to ball. The rows of lamps ARE the
// progress, as in the original: Lit[] is the rules' own lamp memory.
struct PlayerState {
  boolean Lit[52];                   // lamps 0-51
  boolean UnitMade[9];               // bonus 1K-9K, kept through the count
  boolean PadMade[4];                // 10K 20K 30K 40K pad hit
  boolean LaneMade[3];               // double, extra ball, special lanes (spinner)
  boolean DoubleReady;               // the next path collects double bonus
  boolean ExtraBallReady;            // return lanes lit for extra ball
  boolean SpecialReady;              // outlanes lit for special
};
PlayerState Players[4];
PlayerState P;                       // the player who is up

// Per ball
boolean BallScored = false;
boolean Tilted = false;
boolean ShootAgain = false;          // extra ball earned (one at a time)
boolean ExtraBallFromLevel = false;
boolean ExtraBallFromSpecial = false;
boolean RowsBusy = false;            // a top lane or path is changing the rows
boolean AwardShow = false;           // double / extra ball / special show running
boolean FlashOn = false;
byte FlashLamp = 0;
boolean DoubleTaken = false;         // each award once per ball
boolean SpecialTaken = false;
boolean PathOpen = false;            // path start made in the last 2 s
boolean PathEndLockout = false;
byte PathsWaiting = 0;
boolean BonusCounting = false;
boolean Draining = false;            // end-of-ball sequence running
boolean BallDone = false;
boolean SlingLockout[2];
boolean Serving = false;
unsigned long LastOutholeKick = 0;

const machine::AutoFire SolenoidAssociatedSwitches[] = {
  { SW_BUMPER_1, SOL_BUMPER_1, PULSE_BUMPER_MS },
  { SW_BUMPER_2, SOL_BUMPER_2, PULSE_BUMPER_MS },
  { SW_SLINGSHOT_1, SOL_SLINGSHOT_1, PULSE_SLING_MS },
  { SW_SLINGSHOT_2, SOL_SLINGSHOT_2, PULSE_SLING_MS },
};
#define NUM_SOLENOID_SWITCHES (sizeof(SolenoidAssociatedSwitches) / sizeof(machine::AutoFire))

// Forward declarations
void SetCredits(byte credits);
void UpdateCreditDisplay();
void AddToAudit(unsigned short eepromAddress, unsigned long amount);
void AwardReplay(byte sounds);
void AwardReplayLevel();
void ReadOptionSwitches();
void LoadSettings();
void ResetBallState();


/**************************************************************************
    Score slots

    The original doesn't score at once: each kind of award has a counter,
    and one sound with its points is played per count. The lowest numbered
    slot with something in it goes next. While more is waiting a sound is
    cut at its repeat length; the last one plays to its end.
 **************************************************************************/
enum Slot : byte {
  SLOT_TILT = 0,
  SLOT_REPLAY = 4, SLOT_EXTRA_BALL, SLOT_SPECIAL_5000, SLOT_EXTRA_BALL_2500,
  SLOT_STAR_500, SLOT_PATH_START, SLOT_PATH_MADE, SLOT_DOUBLE_BONUS,
  SLOT_BONUS_ADVANCE, SLOT_BONUS_COUNT, SLOT_PATH_SHOW, SLOT_SPINNER_LIT,
  SLOT_THOUSAND, SLOT_SPINNER, SLOT_BUMPER, SLOT_SLING, SLOT_PAUSE,
  NUM_SLOTS
};
struct SlotDef {
  unsigned short points;
  unsigned short repeatMs;           // when something follows
  unsigned short fullMs;             // when nothing does
  const machine::SoundStep *sound;
  byte steps;
};
#define SND(a) a, (byte)(sizeof(a) / sizeof(machine::SoundStep))
const SlotDef Slots[NUM_SLOTS] = {
  {    0, 220, 240, SND(SndTilt) },
  {    0,   0,   0, nullptr, 0 },    // 1-3 exist in the ROM but nothing uses them
  {    0,   0,   0, nullptr, 0 },
  {    0,   0,   0, nullptr, 0 },
  {    0, 124, 140, SND(SndReplay) },
  {    0, 124, 140, SND(SndExtraBall) },
  { 5000,  98, 116, SND(SndSpecial5000) },
  { 2500, 130, 216, SND(SndExtraBall2500) },
  {  500,  90, 208, SND(SndStar500) },
  {  100, 122, 240, SND(SndPathStart) },
  {  100, 122, 240, SND(SndPathMade) },
  {    0, 164, 180, SND(SndDoubleBonus) },
  {    0, 106, 208, SND(SndBonusAdvance) },
  { 1000, 138, 240, SND(SndBonusCount) },
  {    0, 122, 240, SND(SndPathShow) },
  { 1000,  26, 140, SND(SndSpinnerLit) },
  { 1000, 124, 140, SND(SndThousand) },
  {  100,  82, 208, SND(SndSpinner) },
  {  100,  82, 208, SND(SndBumper) },
  {   10,  50, 132, SND(SndSling) },
  {    0,  24,  24, nullptr, 0 },    // a short silence other tasks wait for
};
byte SlotCount[NUM_SLOTS];
byte SlotPlaying = 0xFF;             // 0xFF = none
unsigned long SlotStart = 0;

void AddToSlot(byte slot, byte count) {
  unsigned short total = SlotCount[slot] + count;
  SlotCount[slot] = total > 255 ? 255 : total;
}

boolean SlotEmpty(byte slot) { return SlotCount[slot] == 0; }

boolean AllSlotsEmpty() {
  for (byte slot = 0; slot < NUM_SLOTS; slot++) if (SlotCount[slot]) return false;
  return true;
}

void ClearSlots() {
  memset(SlotCount, 0, sizeof(SlotCount));
  SlotPlaying = 0xFF;
}

void CheckReplays(byte player) {
  for (byte level = 0; level < 3; level++) {
    if (ReplayLevels[level] == 0 || (ReplaysAwarded[player] & (1 << level))) continue;
    if (CurrentScores[player] >= ReplayLevels[level]) {
      ReplaysAwarded[player] |= (1 << level);
      AwardReplayLevel();
    }
  }
}

void AddPoints(unsigned short points) {
  if (!BallScored) {
    // The first points of a ball use up the "shoot again" it was played on
    BallScored = true;
    ShootAgain = false;
  }
  CurrentScores[CurrentPlayer] += points;
  if (CurrentScores[CurrentPlayer] > machine::kMaxScore) CurrentScores[CurrentPlayer] = machine::kMaxScore;
  CheckReplays(CurrentPlayer);
}

void UpdateSlots() {
  if (SlotPlaying != 0xFF) {
    // is anything besides the count now playing waiting?
    boolean more = SlotCount[SlotPlaying] > 1;
    for (byte slot = 0; slot < NUM_SLOTS && !more; slot++) more = (slot != SlotPlaying && SlotCount[slot]);
    unsigned long length = more ? Slots[SlotPlaying].repeatMs : Slots[SlotPlaying].fullMs;
    if ((CurrentTime - SlotStart) < length) return;
    if (SlotCount[SlotPlaying]) SlotCount[SlotPlaying]--;
    SlotPlaying = 0xFF;
  }
  for (byte slot = 0; slot < NUM_SLOTS; slot++) {
    if (!SlotCount[slot]) continue;
    SlotPlaying = slot;
    SlotStart = CurrentTime;
    if (Slots[slot].sound) machine::playSound(Slots[slot].sound, Slots[slot].steps);
    if (Slots[slot].points) AddPoints(Slots[slot].points);
    return;
  }
}


/**************************************************************************
    Task engine

    A task function runs from its last stopping point each time it is
    resumed. Rules for writing one:
      - TASK_BEGIN first, TASK_END last, RETURN to finish early
      - at most one DELAY / WAIT_UNTIL / CALL per source line
      - ordinary local variables are lost at every stop: keep state in
        t.a / t.b (shared with called tasks) or in the globals above
 **************************************************************************/
#define TASK_DEPTH   5
#define MAX_TASKS    20
// Delays count the original's 16.384 ms ticks
#define TICKS_MS(n)  (((unsigned long)(n) * 2048UL) / 125UL)

struct Task;
enum TaskResult : byte { TASK_WAITS, TASK_CALLED, TASK_DONE };
typedef TaskResult (*TaskFn)(Task &t, unsigned short &line);
struct Task {
  TaskFn fn[TASK_DEPTH];
  unsigned short line[TASK_DEPTH];
  byte depth;                        // functions on the stack, 0 = free
  byte a, b;                         // the task's own variables
  const byte *list;                  // TaskLampList
  byte listTicks;
  byte listPos;
  unsigned long wake;
};
Task Tasks[MAX_TASKS];

#define TASK_BEGIN     switch (line) { case 0:
#define TASK_END       } return TASK_DONE;
#define RETURN         return TASK_DONE
#define DELAY(n)       do { line = __LINE__; t.wake = CurrentTime + TICKS_MS(n); return TASK_WAITS; case __LINE__:; } while (0)
#define WAIT_UNTIL(c)  do { line = __LINE__; [[fallthrough]]; case __LINE__: if (!(c)) { t.wake = CurrentTime + 2; return TASK_WAITS; } } while (0)
#define CALL(f)        do { line = __LINE__; return CallTask(t, f); case __LINE__:; } while (0)
#define PLAY_LAMPS(l, n) do { t.list = l; t.listTicks = n; line = __LINE__; return CallTask(t, TaskLampList); case __LINE__:; } while (0)

TaskResult CallTask(Task &t, TaskFn fn) {
  if (t.depth >= TASK_DEPTH) return TASK_CALLED;   // can't happen: nesting is at most 4
  t.fn[t.depth] = fn;
  t.line[t.depth] = 0;
  t.depth++;
  return TASK_CALLED;
}

void StartTask(TaskFn fn, byte a = 0) {
  for (byte n = 0; n < MAX_TASKS; n++) {
    if (Tasks[n].depth) continue;
    Task &t = Tasks[n];
    t.fn[0] = fn;
    t.line[0] = 0;
    t.a = a;
    t.b = 0;
    t.wake = CurrentTime;
    t.depth = 1;
    return;
  }
  Serial.println(F("Out of tasks"));
}

void StopAllTasks() {
  for (byte n = 0; n < MAX_TASKS; n++) Tasks[n].depth = 0;
}

boolean TaskActive(TaskFn fn) {
  for (byte n = 0; n < MAX_TASKS; n++) if (Tasks[n].depth && Tasks[n].fn[0] == fn) return true;
  return false;
}

void RunTasks() {
  for (byte n = 0; n < MAX_TASKS; n++) {
    Task &t = Tasks[n];
    while (t.depth && (long)(CurrentTime - t.wake) >= 0) {
      byte level = t.depth - 1;
      TaskResult result = t.fn[level](t, t.line[level]);
      if (result == TASK_WAITS) break;
      if (result == TASK_DONE && t.depth) t.depth--;
    }
  }
}

// Lamp lists: lamp number, + LAMP_OFF to switch it off, + LAMP_STEP to show
// the result for the list's step time
#define LAMP_OFF    0x40
#define LAMP_STEP   0x80
#define LAMP_END    0xFF
#define ON(n)       (n)
#define OFF(n)      ((n) | LAMP_OFF)
#define ON_(n)      ((n) | LAMP_STEP)
#define OFF_(n)     ((n) | LAMP_OFF | LAMP_STEP)

TaskResult TaskLampList(Task &t, unsigned short &line) {
  TASK_BEGIN
  t.listPos = 0;
  while (t.list[t.listPos] != LAMP_END) {
    P.Lit[t.list[t.listPos] & 0x3F] = !(t.list[t.listPos] & LAMP_OFF);
    if (t.list[t.listPos] & LAMP_STEP) DELAY(t.listTicks);
    t.listPos++;
  }
  TASK_END
}

// The three rows light from the top lanes inwards
const byte ShowRows[] = {
  OFF(29), ON_(13),
  ON(14), ON_(18),
  OFF(13), ON(15), ON(19), ON_(24),
  OFF(14), OFF(18), ON(16), ON(20), ON_(25),
  OFF(15), OFF(19), OFF(24), ON(21), ON_(26),
  OFF(16), OFF(20), OFF(25), ON(22), ON_(27),
  OFF(21), OFF(26), ON_(28),
  OFF(22), OFF(27), ON_(29),
  OFF_(28), LAMP_END };
const byte ShowDouble[] = {
  ON(13), OFF(14), OFF_(15),  OFF(13), ON_(14),  OFF(14), ON_(15),  LAMP_END };
const byte ShowExtraBall[] = {
  ON(18), OFF(19), OFF(20), OFF_(21),  OFF(18), ON_(19),  OFF(19), ON_(20),  OFF(20), ON_(21),  LAMP_END };
const byte ShowSpecial[] = {
  ON(24), OFF(25), OFF(26), OFF(27), OFF_(28),  OFF(24), ON_(25),  OFF(25), ON_(26),  OFF(26), ON_(27),
  OFF(27), ON_(28),  LAMP_END };
// Attract only
const byte ShowPads[] = {
  OFF(31), OFF(34), ON(32), ON(33), ON(35), OFF_(38),   OFF(32), OFF(33), ON(31), ON(34), ON(36), OFF_(35),
  OFF(31), OFF(34), ON(32), ON(33), ON(37), OFF_(36),   OFF(32), OFF(33), ON(31), ON(34), ON(38), OFF_(37),
  LAMP_END };
const byte ShowLanes[] = {
  ON(17), ON(44), ON(49), OFF(48), OFF(46), OFF_(30),   ON(23), ON(45), ON(41), OFF(49), OFF(44), OFF_(17),
  ON(30), ON(46), ON(48), OFF(41), OFF(45), OFF_(23),   LAMP_END };


/**************************************************************************
    Bonus

    1K-9K units and 10K-40K tens, 49K at most. Each ten stops the bonus
    until its own pad target has been hit. That pad also pays the bonus so
    far, which stays lit. The bonus is kept from ball to ball.
 **************************************************************************/

TaskResult TaskAdvanceBonus(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (BonusCounting) DELAY(12);
  if (P.Lit[LAMP_BONUS_10K + 3] && P.Lit[8]) RETURN;          // 49K
  if (Draining) RETURN;
  for (byte ten = 0; ten < 4; ten++) {
    if (P.Lit[LAMP_BONUS_10K + ten] && !P.PadMade[ten]) RETURN;   // waiting for the pad
  }
  if (!P.Lit[8]) {
    for (byte unit = 0; unit < 9; unit++) {
      if (P.Lit[unit]) continue;
      P.Lit[unit] = true;
      P.UnitMade[unit] = true;
      break;
    }
  } else {
    byte ten = 0;                                             // 9K + 1K: the next ten
    for (byte n = 0; n < 3; n++) if (P.Lit[LAMP_BONUS_10K + n]) ten = n + 1;
    P.Lit[LAMP_BONUS_10K + ten] = true;
    for (byte unit = 0; unit < 9; unit++) P.Lit[unit] = P.UnitMade[unit] = false;
  }
  AddToSlot(SLOT_BONUS_ADVANCE, 1);
  TASK_END
}

// 1,000 (2,000 with double bonus, end of ball only)
TaskResult TaskCountOneThousand(Task &t, unsigned short &line) {
  TASK_BEGIN
  AddToSlot(SLOT_BONUS_COUNT, (P.Lit[LAMP_DOUBLE_BONUS] && Draining) ? 2 : 1);
  if (Draining) {
    WAIT_UNTIL(SlotEmpty(SLOT_BONUS_COUNT));
  } else {
    DELAY(6);
  }
  TASK_END
}

TaskResult TaskCountBonus(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (BonusCounting) DELAY(12);
  BonusCounting = true;
  while (true) {
    for (t.b = 9; t.b > 0; t.b--) {
      if (!P.Lit[t.b - 1]) continue;
      P.Lit[t.b - 1] = false;
      CALL(TaskCountOneThousand);
    }
    for (t.b = 4; t.b > 0 && !P.Lit[LAMP_BONUS_10K + t.b - 1]; t.b--) { }
    if (t.b == 0) break;
    P.Lit[LAMP_BONUS_10K + t.b - 1] = false;                  // a ten becomes 9 + 1
    for (byte unit = 0; unit < 9; unit++) P.Lit[unit] = true;
    CALL(TaskCountOneThousand);
  }
  BonusCounting = false;
  TASK_END
}

void RelightTens() {
  for (byte ten = 0; ten < 4; ten++) if (P.PadMade[ten]) P.Lit[LAMP_BONUS_10K + ten] = true;
}

// t.a = 0-3 for the 10K-40K pad
TaskResult TaskPad(Task &t, unsigned short &line) {
  TASK_BEGIN
  AddToSlot(SLOT_THOUSAND, 1);
  if (P.Lit[LAMP_BONUS_10K + t.a] && !P.PadMade[t.a]) {
    P.PadMade[t.a] = true;
    CALL(TaskCountBonus);
    RelightTens();
  } else {
    CALL(TaskAdvanceBonus);
  }
  TASK_END
}


/**************************************************************************
    Awards
 **************************************************************************/

void SpinnerOff() {
  P.Lit[LAMP_SPINNER_1K] = P.Lit[LAMP_SPINNER_2K] = P.Lit[LAMP_SPINNER_3K] = false;
}

// Flashes FlashLamp for as long as FlashOn, and leaves it lit
TaskResult TaskFlash(Task &t, unsigned short &line) {
  TASK_BEGIN
  t.a = FlashLamp;
  do {
    P.Lit[t.a] = false;
    DELAY(5);
    P.Lit[t.a] = true;
    DELAY(5);
  } while (FlashOn);
  TASK_END
}

void StartFlash(byte lamp) {
  FlashLamp = lamp;
  FlashOn = true;
  StartTask(TaskFlash);
}

TaskResult TaskDoubleBonus(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (DoubleTaken) RETURN;
  DoubleTaken = true;
  P.DoubleReady = false;
  AwardShow = true;
  Serial.println(F("Double bonus"));
  Music_Event(MUSIC_EVENT_DOUBLE_BONUS);                           // MUSIC
  AddToSlot(SLOT_DOUBLE_BONUS, 10);
  StartFlash(LAMP_DOUBLE_BONUS);
  for (t.b = 0; t.b < 3; t.b++) PLAY_LAMPS(ShowDouble, 9);
  FlashOn = false;
  P.Lit[LAMP_LANE_DOUBLE] = false;
  P.LaneMade[0] = false;
  P.Lit[13] = P.Lit[14] = P.Lit[LAMP_DOUBLE_BONUS] = true;
  SpinnerOff();
  AwardShow = false;
  TASK_END
}

TaskResult TaskExtraBall(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (ShootAgain) RETURN;                                          // one at a time
  ShootAgain = true;
  P.ExtraBallReady = false;
  AwardShow = true;
  P.Lit[LAMP_RETURN_A_EB] = P.Lit[LAMP_RETURN_B_EB] = false;
  if (!ExtraBallFromSpecial) AddToAudit(EEPROM_EXTRA_BALLS, 1);
  if (!(ExtraBallAward & 0x20)) {
    Serial.println(F("Extra ball"));
    Music_Event(MUSIC_EVENT_EXTRA_BALL);                           // MUSIC
    AddToSlot(SLOT_EXTRA_BALL, 10);
  } else if (!(ExtraBallAward & 0x40)) {
    AddToSlot(SLOT_EXTRA_BALL_2500, 8);                            // 20,000
  } else {
    AddToSlot(SLOT_EXTRA_BALL_2500, 12);                           // 30,000
  }
  if (!ExtraBallFromSpecial) {
    AddToSlot(SLOT_PAUSE, 1);
    if (!ExtraBallFromLevel) {
      StartFlash(LAMP_EXTRA_BALL);
      for (t.b = 0; t.b < 3; t.b++) PLAY_LAMPS(ShowExtraBall, 7);
      FlashOn = false;
      P.LaneMade[1] = false;
      DELAY(12);
      P.Lit[LAMP_LANE_EXTRA_BALL] = false;
      P.Lit[18] = P.Lit[19] = P.Lit[20] = true;
    }
  }
  SpinnerOff();
  AwardShow = false;
  TASK_END
}

// A replay level reached with the "extra ball" option
TaskResult TaskLevelExtraBall(Task &t, unsigned short &line) {
  TASK_BEGIN
  ExtraBallFromLevel = true;
  CALL(TaskExtraBall);
  ExtraBallFromLevel = false;
  TASK_END
}

TaskResult TaskSpecial(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (SpecialTaken) RETURN;
  SpecialTaken = true;
  P.SpecialReady = false;
  AwardShow = true;
  P.Lit[LAMP_OUTLANE_A_SPECIAL] = P.Lit[LAMP_OUTLANE_B_SPECIAL] = false;
  AddToAudit(EEPROM_SPECIALS, 1);
  Serial.println(F("Special"));
  Music_Event(MUSIC_EVENT_SPECIAL);                                // MUSIC
  if (SpecialAward == 0x40) {
    AddToSlot(SLOT_SPECIAL_5000, 10);                              // 50,000
  } else if (SpecialAward == 0x50) {
    AddToSlot(SLOT_SPECIAL_5000, 12);                              // 60,000
  } else if (SpecialAward == 0x10) {
    ExtraBallFromSpecial = true;
    CALL(TaskExtraBall);
    ExtraBallFromSpecial = false;
    AwardShow = true;
  } else {
    AwardReplay(16);
  }
  AddToSlot(SLOT_PAUSE, 1);
  StartFlash(LAMP_SPECIAL);
  for (t.b = 0; t.b < 3; t.b++) PLAY_LAMPS(ShowSpecial, 6);
  FlashOn = false;
  P.LaneMade[2] = false;
  DELAY(12);
  P.Lit[LAMP_LANE_SPECIAL] = false;
  P.Lit[24] = P.Lit[25] = P.Lit[26] = P.Lit[27] = true;
  SpinnerOff();
  AwardShow = false;
  TASK_END
}

// Looks at the three rows after any advance: gets the last-step lanes ready
// and hands out completed awards
void CheckRows() {
  RowsBusy = false;
  if (P.Lit[15] && !P.Lit[LAMP_DOUBLE_BONUS]) P.DoubleReady = true;
  if (P.Lit[LAMP_DOUBLE_BONUS]) StartTask(TaskDoubleBonus);

  if (P.Lit[21] && !ShootAgain && !P.ExtraBallReady) {
    P.ExtraBallReady = true;
    if (!LanesNeverLit) {
      if (!OneSideLit) P.Lit[LAMP_RETURN_A_EB] = P.Lit[LAMP_RETURN_B_EB] = true;
      else if (!P.Lit[LAMP_RETURN_B_EB]) P.Lit[LAMP_RETURN_A_EB] = true;
    }
  }
  if (P.Lit[LAMP_EXTRA_BALL]) StartTask(TaskExtraBall);

  if (P.Lit[28] && !SpecialTaken && !P.SpecialReady) {
    P.SpecialReady = true;
    if (!LanesNeverLit) {
      if (!OneSideLit) P.Lit[LAMP_OUTLANE_A_SPECIAL] = P.Lit[LAMP_OUTLANE_B_SPECIAL] = true;
      else if (!P.Lit[LAMP_OUTLANE_A_SPECIAL]) P.Lit[LAMP_OUTLANE_B_SPECIAL] = true;
    }
  }
  if (P.Lit[LAMP_SPECIAL]) StartTask(TaskSpecial);
}


/**************************************************************************
    Top lanes, Path of Victory, spinner
 **************************************************************************/

// The rows: first lamp, last lamp a top lane can light (the lamp after it is
// the award, which only a path or a lit lane collects), and the lane's lamp
struct Row { byte first, last, laneLamp; };
const Row Rows[3] = {
  { LAMP_DOUBLE_1,     15, LAMP_LANE_DOUBLE },
  { LAMP_EXTRA_BALL_1, 21, LAMP_LANE_EXTRA_BALL },
  { LAMP_SPECIAL_1,    28, LAMP_LANE_SPECIAL },
};

// First unlit lamp of a row, last + 1 when full
byte RowNext(byte row) {
  byte lamp = Rows[row].first;
  while (lamp <= Rows[row].last && P.Lit[lamp]) lamp++;
  return lamp;
}

// t.a = row
TaskResult TaskTopLane(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (RowsBusy) RETURN;
  RowsBusy = true;
  AddToSlot(SLOT_THOUSAND, 3);
  CALL(TaskAdvanceBonus);
  P.LaneMade[t.a] = true;
  P.Lit[Rows[t.a].laneLamp] = true;
  if (RowNext(t.a) == Rows[t.a].first || (!LanesAdvanceOnce && RowNext(t.a) <= Rows[t.a].last)) {
    P.Lit[RowNext(t.a)] = true;
    CheckRows();
  }
  RowsBusy = false;
  // All three lanes: the spinner goes up a step (1,000, 2,000, 3,000)
  if (P.LaneMade[0] && P.LaneMade[1] && P.LaneMade[2]) {
    if (!P.Lit[LAMP_SPINNER_1K]) P.Lit[LAMP_SPINNER_1K] = true;
    else if (!P.Lit[LAMP_SPINNER_2K]) P.Lit[LAMP_SPINNER_2K] = true;
    else P.Lit[LAMP_SPINNER_3K] = true;
    P.LaneMade[0] = P.LaneMade[1] = P.LaneMade[2] = false;
  }
  TASK_END
}

TaskResult TaskPathStart(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (PathOpen) RETURN;
  PathOpen = true;
  AddToSlot(SLOT_PATH_START, 5);
  DELAY(125);
  PathOpen = false;
  TASK_END
}

// Every row whose first lamp is lit gets one more, and pays 1,000 for each
// lamp it then has. This is the only way (besides lit lanes) to reach an award.
TaskResult TaskPathOfVictory(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (RowsBusy) {
    PathsWaiting++;
    RETURN;
  }
  RowsBusy = true;
  do DELAY(12); while (AwardShow);
  Serial.println(F("Path of Victory"));
  Music_Event(MUSIC_EVENT_PATH);                                   // MUSIC
  while (true) {
    // Remember how far each row had got: the show runs over the same lamps
    t.a = (RowNext(0) - Rows[0].first) | ((RowNext(1) - Rows[1].first) << 4);
    t.b = RowNext(2) - Rows[2].first;
    AddToSlot(SLOT_PATH_SHOW, 15);
    PLAY_LAMPS(ShowRows, 8);
    PLAY_LAMPS(ShowRows, 8);
    P.Lit[LAMP_SPECIAL] = false;
    for (byte row = 0; row < 3; row++) {
      byte made = (row == 0) ? (t.a & 0x0F) : (row == 1) ? (t.a >> 4) : t.b;
      if (!made) continue;
      for (byte n = 0; n <= made; n++) P.Lit[Rows[row].first + n] = true;
      AddToSlot(SLOT_THOUSAND, made + 1);
    }
    if (!PathsWaiting) break;
    PathsWaiting--;
  }
  CheckRows();
  TASK_END
}

TaskResult TaskPathEnd(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (PathEndLockout) RETURN;
  PathEndLockout = true;
  DELAY(25);
  PathEndLockout = false;
  if (!PathOpen) {
    AddToSlot(SLOT_BUMPER, 5);
    RETURN;
  }
  AddToSlot(SLOT_PATH_MADE, 5);
  CALL(TaskPathOfVictory);
  TASK_END
}


/**************************************************************************
    The other playfield switches
 **************************************************************************/

// Return lanes and outlanes. t.a = index
struct Lane { byte lamp; byte thousands; TaskFn award; };
const Lane Lanes[4] = {
  { LAMP_OUTLANE_A_SPECIAL, 5, TaskSpecial },
  { LAMP_RETURN_A_EB,       3, TaskExtraBall },
  { LAMP_RETURN_B_EB,       3, TaskExtraBall },
  { LAMP_OUTLANE_B_SPECIAL, 5, TaskSpecial },
};
TaskResult TaskLane(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (P.Lit[Lanes[t.a].lamp]) StartTask(Lanes[t.a].award);
  WAIT_UNTIL(SlotEmpty(SLOT_PAUSE));
  AddToSlot(SLOT_THOUSAND, Lanes[t.a].thousands);
  CALL(TaskAdvanceBonus);
  TASK_END
}

TaskResult TaskBumper(Task &t, unsigned short &line) {
  TASK_BEGIN
  DELAY(6);
  AddToSlot(SLOT_BUMPER, 1);
  TASK_END
}

void SwapLit(byte lampA, byte lampB) {
  boolean keep = P.Lit[lampA];
  P.Lit[lampA] = P.Lit[lampB];
  P.Lit[lampB] = keep;
}

// t.a = side
TaskResult TaskSling(Task &t, unsigned short &line) {
  TASK_BEGIN
  if (SlingLockout[t.a]) RETURN;
  SlingLockout[t.a] = true;
  AddToSlot(SLOT_SLING, 1);
  DELAY(15);
  SlingLockout[t.a] = false;
  if (OneSideLit) {
    SwapLit(LAMP_RETURN_A_EB, LAMP_RETURN_B_EB);
    SwapLit(LAMP_OUTLANE_A_SPECIAL, LAMP_OUTLANE_B_SPECIAL);
  }
  TASK_END
}

void SpinnerHit() {
  if (P.Lit[LAMP_SPINNER_3K]) AddToSlot(SLOT_SPINNER_LIT, 3);
  else if (P.Lit[LAMP_SPINNER_2K]) AddToSlot(SLOT_SPINNER_LIT, 2);
  else if (P.Lit[LAMP_SPINNER_1K]) AddToSlot(SLOT_SPINNER_LIT, 1);
  else AddToSlot(SLOT_SPINNER, 1);
}


/**************************************************************************
    End of ball
 **************************************************************************/

// What a new ball does not get back
void ClearSpentRows() {
  if (P.Lit[LAMP_DOUBLE_BONUS] || (RowsReset && P.Lit[15])) {
    for (byte lamp = LAMP_DOUBLE_1; lamp <= LAMP_LANE_DOUBLE; lamp++) P.Lit[lamp] = false;
    P.DoubleReady = false;
  }
  if (P.Lit[LAMP_EXTRA_BALL] || (RowsReset && P.Lit[21])) {
    for (byte lamp = LAMP_EXTRA_BALL_1; lamp <= LAMP_LANE_EXTRA_BALL; lamp++) P.Lit[lamp] = false;
    P.Lit[LAMP_RETURN_A_EB] = P.Lit[LAMP_RETURN_B_EB] = false;
    P.ExtraBallReady = false;
  }
  if (P.Lit[LAMP_SPECIAL] || (RowsReset && P.Lit[28])) {
    for (byte lamp = LAMP_SPECIAL_1; lamp <= LAMP_LANE_SPECIAL; lamp++) P.Lit[lamp] = false;
    P.Lit[LAMP_OUTLANE_A_SPECIAL] = P.Lit[LAMP_OUTLANE_B_SPECIAL] = false;
    P.SpecialReady = false;
  }
  if (InlanesReset) for (byte lamp = LAMP_OUTLANE_A_SPECIAL; lamp <= LAMP_OUTLANE_B_SPECIAL; lamp++) P.Lit[lamp] = false;
}

// Puts the bonus back for this player's next ball
void RestoreBonus(boolean waitingForPad) {
  if (P.PadMade[3]) {                                         // 40K pad: start over
    for (byte ten = 0; ten < 4; ten++) P.PadMade[ten] = false;
    for (byte unit = 0; unit < 9; unit++) P.UnitMade[unit] = false;
  }
  if (Tilted && waitingForPad) return;                        // the tens are still lit
  RelightTens();
  if (waitingForPad) {
    byte ten = 0;
    while (ten < 3 && P.Lit[LAMP_BONUS_10K + ten]) ten++;
    P.Lit[LAMP_BONUS_10K + ten] = true;
  }
  for (byte unit = 0; unit < 9 && P.UnitMade[unit]; unit++) P.Lit[unit] = true;
}

// The ball is in the outhole
TaskResult TaskDrain(Task &t, unsigned short &line) {
  TASK_BEGIN
  DELAY(15);
  if (!machine::switchClosed(SW_OUTHOLE)) {                   // it bounced out
    Draining = false;
    RETURN;
  }
  if (!Tilted) {
    if (!BallScored && AllSlotsEmpty()) {
      BallDone = true;                                        // no score: served again
      RETURN;
    }
    // Bumpers and slings off; the flippers stay on between balls, as in the ROM
    machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
    AddToSlot(SLOT_PAUSE, 1);
    WAIT_UNTIL(SlotEmpty(SLOT_PAUSE));
    // The original lets a show run on into the next ball. Here it finishes
    // first, so it can't leave a row half lit.
    WAIT_UNTIL(!RowsBusy && !AwardShow && !TaskActive(TaskFlash));
  }
  t.a = 0;                                                    // a ten is waiting for its pad
  for (byte ten = 0; ten < 4; ten++) if (P.Lit[LAMP_BONUS_10K + ten] && !P.PadMade[ten]) t.a = 1;
  if (!Tilted) CALL(TaskCountBonus);
  if (Tilted) {
    // Only the tens survive a tilt
    for (byte lamp = 0; lamp < 52; lamp++) {
      if (lamp < LAMP_BONUS_10K || lamp > LAMP_BONUS_10K + 3) P.Lit[lamp] = false;
    }
    P.DoubleReady = P.ExtraBallReady = P.SpecialReady = false;
  }
  RestoreBonus(t.a != 0);
  WAIT_UNTIL(AllSlotsEmpty());
  ClearSpentRows();
  BallDone = true;
  TASK_END
}

TaskResult TaskTilt(Task &t, unsigned short &line) {
  TASK_BEGIN
  do {
    AddToSlot(SLOT_TILT, 10);
    do DELAY(62); while (!machine::switchClosed(SW_TILT) && !machine::switchClosed(SW_OUTHOLE));
  } while (machine::switchClosed(SW_TILT));
  if (!BallScored) ShootAgain = false;
  while (!BallDone) {                                         // again if the ball bounces out
    WAIT_UNTIL(machine::switchClosed(SW_OUTHOLE));
    Draining = true;
    CALL(TaskDrain);
  }
  TASK_END
}


/**************************************************************************
    Attract mode light show (four tasks, as in the ROM)
 **************************************************************************/

TaskResult TaskAttractRows(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (true) PLAY_LAMPS(ShowRows, 8);
  TASK_END
}
TaskResult TaskAttractPads(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (true) PLAY_LAMPS(ShowPads, 18);
  TASK_END
}
TaskResult TaskAttractLanes(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (true) PLAY_LAMPS(ShowLanes, 12);
  TASK_END
}
// The bonus lamps 1K-40K fill up, then empty from the bottom
TaskResult TaskAttractBonus(Task &t, unsigned short &line) {
  TASK_BEGIN
  while (true) {
    for (t.a = 0; t.a < 13; t.a++) {
      P.Lit[t.a] = true;
      DELAY(5);
    }
    for (t.a = 0; t.a < 13; t.a++) {
      P.Lit[t.a] = false;
      DELAY(5);
    }
  }
  TASK_END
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
  LevelsGiveExtraBall = (dip0 & DIP0_LEVEL_EXTRA_BALL) ? true : false;
  InlanesReset = (dip0 & DIP0_INLANES_RESET) ? true : false;
  LanesAdvanceOnce = (dip1 & DIP1_LANES_ONCE) ? true : false;
  OneSideLit = (dip1 & DIP1_ONE_SIDE_LIT) ? true : false;
  LanesNeverLit = (dip2 & DIP2_LANES_NEVER_LIT) ? true : false;
  RowsReset = (dip3 & DIP3_ROWS_RESET) ? true : false;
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
             " MAXCREDITS %d SPECIAL %s COINLEFT %u/%u COINRIGHT %u/%u HSREPLAYS %d\n",
             (dip0 & DIP0_FREE_PLAY) ? 1 : 0, (dip0 & DIP0_FIVE_BALLS) ? 5 : 3,
             (machine::optionBank(1) & DIP1_EXTRA_BALL_MASK) ? 0 : 1, (dip0 & DIP0_MATCH_OFF) ? 0 : 1,
             (machine::optionBank(2) & DIP2_HSTD_OFF) ? 0 : 1, machine::brightness(),
             ((dip0 & DIP0_MAX_CREDITS_MASK) + 1) * 5, SpecialName(),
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
    out.println(F("ERR SET FREEPLAY|BALLS|EXTRABALL|MATCH|HSTD|BRIGHT|MAXCREDITS|SPECIAL|COINLEFT|COINRIGHT|HSREPLAYS value"));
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

// One credit, with the replay sound played `sounds` times
void AwardReplay(byte sounds) {
  SetCredits(Credits + 1);
  AddToAudit(EEPROM_TOTAL_REPLAYS, 1);
  UpdateCreditDisplay();
  AddToSlot(SLOT_REPLAY, sounds);
  Music_Event(MUSIC_EVENT_REPLAY);                                 // MUSIC
  Serial.println(F("Replay"));
}

void AwardReplayLevel() {
  if (LevelsGiveExtraBall) StartTask(TaskLevelExtraBall);
  else AwardReplay(3);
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
                     PULSE_COUNTER_MS, true);
  if (chuteCount >= coins) {
    chuteCount = 0;
    SetCredits(Credits + credits);
    UpdateCreditDisplay();
  }
}


/**************************************************************************
    Lamps and displays
 **************************************************************************/

void ShowRuleLamps() {
  for (byte lamp = 0; lamp < 52; lamp++) machine::setLamp(lamp, P.Lit[lamp]);
}

void ShowPlayfieldLamps() {
  ShowRuleLamps();
  // What a path would collect, and the pads the bonus is waiting for:
  // 37 ticks on, 18 off
  boolean blink = (CurrentTime % TICKS_MS(55)) < TICKS_MS(37);
  machine::setLamp(LAMP_PATH_DOUBLE, P.DoubleReady && blink);
  machine::setLamp(LAMP_PATH_EXTRA_BALL, P.ExtraBallReady && blink);
  machine::setLamp(LAMP_PATH_SPECIAL, P.SpecialReady && blink);
  const byte padLamp[4] = { LAMP_PAD_10K, LAMP_PAD_20K, LAMP_PAD_30K, LAMP_PAD_40K };
  for (byte ten = 0; ten < 4; ten++) {
    machine::setLamp(padLamp[ten], P.Lit[LAMP_BONUS_10K + ten] && !P.PadMade[ten] && blink);
  }
  machine::setLamp(LAMP_SHOOT_AGAIN, ShootAgain && ExtraBallAward == 0 && (CurrentTime % TICKS_MS(24)) >= TICKS_MS(12));

  machine::setLamp(LAMP_TILT, Tilted);
  machine::setLamp(LAMP_BALL_IN_PLAY, 1);
  machine::setLamp(LAMP_GAME_OVER, 0);
  machine::setLamp(LAMP_MATCH, 0);
  machine::setLamp(LAMP_HIGH_SCORE, 0);
}

void ShowPlayerScores(boolean flashCurrentPlayer) {
  for (byte player = 0; player < machine::kNumPlayerDisplays; player++) {
    if (player >= CurrentNumPlayers) {
      machine::setScoreMask(player, 0);
    } else if (flashCurrentPlayer && player == CurrentPlayer && (CurrentTime % 530) >= 400) {
      // Up player flashes until the ball scores: ~400 ms on, ~130 ms off
      machine::setScoreMask(player, 0);
    } else {
      machine::setScore(player, CurrentScores[player], true, 2);
    }
  }
}


/**************************************************************************
    Switches
 **************************************************************************/

void HandleGameplaySwitch(byte switchHit) {
  if (Tilted) return;
  switch (switchHit) {
    case SW_TILT:
      Tilted = true;
      StopAllTasks();
      ClearSlots();
      ResetBallState();
      machine::setFlippers(false);
      machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
      AddToAudit(EEPROM_TILTS, 1);
      Music_Event(MUSIC_EVENT_TILT);                               // MUSIC
      Serial.println(F("Tilt"));
      StartTask(TaskTilt);
      break;

    case SW_STAR_500: AddToSlot(SLOT_STAR_500, 1); break;
    case SW_50_POINT: AddToSlot(SLOT_SLING, 5); break;
    case SW_PATH_START_1: case SW_PATH_START_2: case SW_PATH_START_3:
      StartTask(TaskPathStart);
      break;
    case SW_PATH_END:         StartTask(TaskPathEnd); break;
    case SW_LANE_DOUBLE:      StartTask(TaskTopLane, 0); break;
    case SW_LANE_EXTRA_BALL:  StartTask(TaskTopLane, 1); break;
    case SW_LANE_SPECIAL:     StartTask(TaskTopLane, 2); break;
    case SW_OUTLANE_A:        StartTask(TaskLane, 0); break;
    case SW_RETURN_A:         StartTask(TaskLane, 1); break;
    case SW_RETURN_B:         StartTask(TaskLane, 2); break;
    case SW_OUTLANE_B:        StartTask(TaskLane, 3); break;
    case SW_PAD_10K:          StartTask(TaskPad, 0); break;
    case SW_PAD_20K:          StartTask(TaskPad, 1); break;
    case SW_PAD_30K:          StartTask(TaskPad, 2); break;
    case SW_PAD_40K:          StartTask(TaskPad, 3); break;
    case SW_SPINNER:          SpinnerHit(); break;
    case SW_BUMPER_1: case SW_BUMPER_2:
      StartTask(TaskBumper);
      break;
    case SW_SLINGSHOT_1:      StartTask(TaskSling, 0); break;
    case SW_SLINGSHOT_2:      StartTask(TaskSling, 1); break;
  }
}

// Coin / test switches, any state. Returns a new machine state, or the current one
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
  ReplaysAwarded[CurrentNumPlayers] = 0;
  memset(&Players[CurrentNumPlayers], 0, sizeof(PlayerState));
  CurrentNumPlayers++;
  UpdateCreditDisplay();
  machine::pulseCoil(SOL_TOTAL_PLAYS_COUNTER, PULSE_COUNTER_MS, true);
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
    StopAllTasks();
    ClearSlots();
    memset(&P, 0, sizeof(P));
    StartTask(TaskAttractRows);
    StartTask(TaskAttractPads);
    StartTask(TaskAttractLanes);
    StartTask(TaskAttractBonus);
    AttractStartTime = CurrentTime;
    Music_Attract();                                               // MUSIC
    UpdateCreditDisplay();
    if (LastMatchValue != 0xFF) machine::setMatch(LastMatchValue, true, true);
    else machine::setBallInPlay(0, false);
  }

  // Previous scores, alternating with the high score every ~2.1 s. The ROM
  // shows the high score on all four displays; here only player 1's shows
  // it, as on Superman (fewer lit digits = less buzz in the speaker).
  boolean showHighScore = HighScoreEnabled && HighScore && (((CurrentTime - AttractStartTime) / 2100) % 2);
  for (byte player = 0; player < machine::kNumPlayerDisplays; player++) {
    if (showHighScore) {
      if (player == 0) machine::setScore(player, HighScore, true, 2);
      else machine::setScoreMask(player, 0);
    }
    else if (player < CurrentNumPlayers) machine::setScore(player, CurrentScores[player], true, 2);
    else machine::setScoreMask(player, 0);
  }
  RunTasks();
  ShowRuleLamps();
  machine::setLamp(LAMP_HIGH_SCORE, showHighScore);
  // Back box: lamp 62 until the first game, then GAME OVER and MATCH
  machine::setLamp(LAMP_BALL_IN_PLAY, !GamePlayedSincePowerUp);
  machine::setLamp(LAMP_GAME_OVER, GamePlayedSincePowerUp);
  machine::setLamp(LAMP_MATCH, GamePlayedSincePowerUp && LastMatchValue != 0xFF);
  machine::setLamp(LAMP_TILT, 0);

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
    Game and ball start
 **************************************************************************/

int InitGamePlay() {
  CurrentNumPlayers = 0;
  if (!AddPlayer()) return MACHINE_STATE_ATTRACT;
  CurrentPlayer = 0;
  CurrentBallInPlay = 1;
  LastMatchValue = 0xFF;
  GameStartTime = CurrentTime;
  GamePlayedSincePowerUp = true;
  ShootAgain = false;
  P = Players[0];
  machine::allLampsOff();
  machine::enableCoils();
  Music_GameStart();                                               // MUSIC
  Serial.println(F("Game start"));
  return MACHINE_STATE_INIT_NEW_BALL;
}

// Lockouts and shows that must not outlive their tasks
void ResetBallState() {
  ExtraBallFromLevel = ExtraBallFromSpecial = false;
  RowsBusy = AwardShow = FlashOn = false;
  PathOpen = PathEndLockout = false;
  PathsWaiting = 0;
  BonusCounting = Draining = BallDone = false;
  SlingLockout[0] = SlingLockout[1] = false;
}

int InitNewBall() {
  StopAllTasks();
  ClearSlots();
  ResetBallState();
  DoubleTaken = SpecialTaken = false;
  BallScored = false;
  Tilted = false;
  if (!P.Lit[LAMP_BONUS_10K]) P.Lit[0] = P.UnitMade[0] = true;     // 1K to start with

  // Re-arm the coils if the I/O board's overcurrent sense tripped them
  if (machine::coilsTripped()) machine::enableCoils();
  machine::setFlippers(true);
  machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, NUM_SOLENOID_SWITCHES);
  machine::setBallInPlay(CurrentBallInPlay, true, false);
  UpdateCreditDisplay();

  machine::pulseCoil(SOL_OUTHOLE, PULSE_OUTHOLE_MS, true);
  LastOutholeKick = CurrentTime;
  Serving = true;
  Music_BallStart();                                               // MUSIC

  Serial.print(F("Ball "));
  Serial.print(CurrentBallInPlay);
  Serial.print(F(" player "));
  Serial.println(CurrentPlayer + 1);
  return MACHINE_STATE_NORMAL_GAMEPLAY;
}

int ManageGameMode() {
  byte switchHit;
  while ((switchHit = machine::nextSwitch()) != machine::kNoSwitch) {
    if (switchHit == SW_START) {
      if (CurrentBallInPlay == 1) AddPlayer();
      continue;
    }
    if (switchHit == SW_COIN_RIGHT || switchHit == SW_COIN_LEFT || switchHit == SW_COIN_DOOR_TEST || switchHit == machine::kTestButton) {
      int state = HandleCabinetSwitch(switchHit);
      if (state != MachineState) return state;
      continue;
    }
    HandleGameplaySwitch(switchHit);
  }

  // The kicker gets another go every 62 ticks until the ball has left
  if (Serving && (CurrentTime - LastOutholeKick) >= TICKS_MS(62)) {
    if (machine::switchClosed(SW_OUTHOLE) && !Tilted) {
      machine::pulseCoil(SOL_OUTHOLE, PULSE_OUTHOLE_MS, true);
      LastOutholeKick = CurrentTime;
    } else {
      Serving = false;
    }
  }
  if (!Serving && !Tilted && !Draining && machine::switchClosed(SW_OUTHOLE)) {
    Draining = true;
    StartTask(TaskDrain);
  }

  RunTasks();
  UpdateSlots();
  ShowPlayfieldLamps();
  ShowPlayerScores(!BallScored);
  return BallDone ? MACHINE_STATE_BALL_OVER : MACHINE_STATE_NORMAL_GAMEPLAY;
}

int BallOver() {
  if (!BallScored && !Tilted) {
    Serial.println(F("No score - ball served again"));
    return MACHINE_STATE_INIT_NEW_BALL;
  }
  if (ShootAgain && !(ExtraBallAward & 0x20)) {
    // ShootAgain stays on until this next ball scores
    Music_Event(MUSIC_EVENT_SHOOT_AGAIN);                          // MUSIC
    Serial.println(F("Shoot again"));
    return MACHINE_STATE_INIT_NEW_BALL;
  }
  ShootAgain = false;

  Players[CurrentPlayer] = P;
  CurrentPlayer++;
  if (CurrentPlayer >= CurrentNumPlayers) {
    CurrentPlayer = 0;
    CurrentBallInPlay++;
  }
  if (CurrentBallInPlay > BallsPerGame) return MACHINE_STATE_MATCH_MODE;
  P = Players[CurrentPlayer];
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
    StopAllTasks();
    ClearSlots();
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
        for (byte count = 0; count < HighScoreReplays; count++) AwardReplay(3);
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
          AwardReplay(3);
        }
      }
    }
  }

  UpdateSlots();
  ShowPlayerScores(false);
  UpdateCreditDisplay();
  if ((CurrentTime - MatchStartTime) > 3000 && AllSlotsEmpty()) return MACHINE_STATE_ATTRACT;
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
    StopAllTasks();
    ClearSlots();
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
      machine::playSound(Slots[SLOT_BUMPER].sound, Slots[SLOT_BUMPER].steps);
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

      HELLO            -> READY HERCULES <version>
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
                          50000|60000> COINLEFT <coins/credits>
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
    out.print(F("READY HERCULES "));
    out.println(HERCULES_VERSION);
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
    StopAllTasks();
    ClearSlots();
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
    Entry points (called through Game.h)
 **************************************************************************/

void Hercules_Setup(HerculesEventFn eventOut) {
  EventOut = eventOut;
  Serial.print(F("Hercules S3 MPU v"));
  Serial.println(HERCULES_VERSION);

  ReadOptionSwitches();
  LoadSettings();
  machine::setAutoFire(SolenoidAssociatedSwitches, NUM_SOLENOID_SWITCHES, 0);
  machine::enableCoils();
  Music_Begin();                                                   // MUSIC
  Leds_Begin();                                                    // LEDS
  MachineState = MACHINE_STATE_ATTRACT;
  MachineStateChanged = true;
}

void Hercules_Loop() {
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
  if (machine::optionsVersion() != OptionsVersionRead && !Hercules_GameRunning()) {
    ReadOptionSwitches();
    if (MachineState == MACHINE_STATE_ATTRACT) UpdateCreditDisplay();
  }

  UpdateCoinLockout();
  Music_Update(CurrentTime);                                       // MUSIC
  Leds_Update(CurrentTime);                                        // LEDS
}

// The console / web page can ask to enter or leave remote test between
// states, as the ESP32 link did from loop()
void Hercules_Command(char *line, Print &out) {
  CurrentTime = millis();
  int newState = HandleRemoteLine(line, MachineState, out);
  if (newState != MachineState) {
    MachineStateChanged = true;
    MachineState = newState;
  }
}

bool Hercules_GameRunning() {
  return MachineState >= 0 && MachineState != MACHINE_STATE_ATTRACT && MachineState != MACHINE_STATE_REMOTE_TEST;
}

// 1 = tilt, 2-17 = the score slots from SLOT_REPLAY on
void Hercules_PlaySound(uint8_t number) {
  if (number < 1 || number > kHerculesSounds) return;
  byte slot = number == 1 ? (byte)SLOT_TILT : (byte)(SLOT_REPLAY + number - 2);
  machine::playSound(Slots[slot].sound, Slots[slot].steps);
}
static_assert(SLOT_REPLAY + kHerculesSounds - 2 == SLOT_SLING, "kHerculesSounds");

#endif  // GAME == GAME_HERCULES
