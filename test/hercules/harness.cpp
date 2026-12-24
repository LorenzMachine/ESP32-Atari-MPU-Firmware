/**************************************************************************
    harness.cpp - runs HerculesRules.cpp on a PC against a simulated machine.
    Reads a script on stdin, 1 ms per loop():
      D a b c d   option banks      T a b c   replay levels     G   coin + start
      P sw hold gap   press a switch     S sw 0|1   hold / release a switch
      Z               print the game state
      R ms            wait               X         snapshot (902 ms): scores,
                                                    lamps (* = blinking), coils
 **************************************************************************/
#include "../../Superman_S3MPU/src/game/HerculesRules.cpp"
#include <deque>
#include <map>
#include <string>
#include <vector>

SerialMock Serial;
static unsigned long Now = 0;
unsigned long millis() { return Now; }

static bool Sw[64], Lamp[64], Aux[8], Enabled, Flip;
static std::deque<uint8_t> Events;
static std::vector<int> Coils;
static uint8_t Banks[4] = {5, 0, 2, 2};
static uint16_t Version = 1;
static std::map<int, uint8_t> Mem;
static uint32_t Shown[4]; static bool Visible[4];
static const machine::AutoFire *Auto; static uint8_t AutoActive;
static unsigned long LastFire[64];

static void Fire(int coil) { Coils.push_back(coil); if (coil == 15) Sw[1] = false; }
static void SetSwitch(int sw, bool on) {
  if (on && !Sw[sw]) {
    Events.push_back(sw);
    for (int n = 0; n < AutoActive; n++) {
      if (Auto[n].sw != sw || !Enabled) continue;
      if (LastFire[sw] && Auto[n].recycleMs && Now - LastFire[sw] < Auto[n].recycleMs) continue;
      LastFire[sw] = Now;
      Fire(Auto[n].coil);
    }
  }
  Sw[sw] = on;
}
namespace machine {
uint8_t nextSwitch() { if (Events.empty()) return kNoSwitch; uint8_t s = Events.front(); Events.pop_front(); return s; }
bool switchClosed(uint8_t s) { return s < 64 && Sw[s]; }
bool testButtonHeld() { return false; }
void clearSwitchEvents() { Events.clear(); }
void injectSwitch(uint8_t s) { Events.push_back(s); }
void setAutoFire(const AutoFire *l, uint8_t, uint8_t a) { Auto = l; AutoActive = a; }
void pulseCoil(uint8_t c, uint16_t, bool even) { if (Enabled || even) Fire(c); }
void pulseCoilNow(uint8_t c, uint16_t) { if (Enabled) Fire(c); }
void enableCoils() { Enabled = true; }
void disableCoils() { Enabled = false; }
bool coilsEnabled() { return Enabled; }
bool coilsArmed() { return Enabled; }
bool coilsTripped() { return false; }
void setAux(uint8_t o, bool on) { Aux[o & 7] = on; }
bool aux(uint8_t o) { return Aux[o & 7]; }
void setFlippers(bool e) { Flip = e; }
bool flippersEnabled() { return Flip; }
void setCoinLockout(bool on) { Aux[1] = on; }
void setLamp(uint8_t l, bool on) { if (l < 64) Lamp[l] = on; }
bool lamp(uint8_t l) { return Lamp[l & 63]; }
void allLampsOff() { memset(Lamp, 0, sizeof(Lamp)); }
uint8_t setScore(uint8_t p, uint32_t v, bool, uint8_t) { Shown[p] = v; Visible[p] = true; return 0x3F; }
void setScoreMask(uint8_t p, uint8_t m) { Visible[p] = m != 0; }
uint8_t scoreMask(uint8_t p) { return Visible[p] ? 0x3F : 0; }
void setCredits(int, bool, bool) {}
void setBallInPlay(int, bool, bool) {}
void setMatch(int, bool, bool) {}
void setDigit(uint8_t, uint8_t, uint8_t) {}
void blankAllDisplays() { memset(Visible, 0, sizeof(Visible)); }
uint8_t setBrightness(uint8_t p) { return p; }
uint8_t brightness() { return 75; }
void playSound(const SoundStep *, uint8_t) {}
bool soundPlaying() { return false; }
void stopSound() {}
uint8_t optionBank(uint8_t b) { return Banks[b & 3]; }
void setOptionBank(uint8_t b, uint8_t v) { Banks[b & 3] = v; Version++; }
uint16_t optionsVersion() { return Version; }
uint8_t nextOptionChange() { return 0; }
uint8_t readByte(uint16_t a) { return Mem.count(a) ? Mem[a] : 0; }
void writeByte(uint16_t a, uint8_t v) { Mem[a] = v; }
uint32_t readU32(uint16_t a, uint32_t d) { if (!Mem.count(a)) return d; uint32_t v = 0; for (int k = 3; k >= 0; k--) v = v << 8 | Mem[a + k]; return v; }
void writeU32(uint16_t a, uint32_t v) { for (int k = 0; k < 4; k++) Mem[a + k] = v >> (8 * k); }
void factoryReset() { Mem.clear(); }
void setSoundLevel(uint16_t) {}
}  // namespace machine

void Music_Begin() {} void Music_Update(unsigned long) {} void Music_Attract() {} void Music_GameStart() {}
void Music_BallStart() {} void Music_GameOver() {} void Music_Off() {} void Music_Event(byte) {}
byte Music_GetMode() { return 0; }
boolean Music_HandleCommand(const char *, const char *, const char *, Print &, boolean) { return false; }
void Leds_Begin() {} void Leds_Update(unsigned long) {} void Leds_SetContext(byte) {} void Leds_Event(byte) {}
boolean Leds_HandleFeed(const char *, const char *) { return false; }
boolean Leds_HandleCommand(const char *, const char *, const char *, Print &) { return false; }

static void Run(int ms) { while (ms-- > 0) { Now++; Hercules_Loop(); } }
static void Press(int sw, int hold, int gap) { SetSwitch(sw, true); Run(hold); SetSwitch(sw, false); Run(gap); }

int main() {
  char line[200];
  unsigned levels[3] = {0, 0, 0};
  while (fgets(line, sizeof(line), stdin)) {
    int a = 0, b = 0, c = 0, d = 0;
    sscanf(line + 1, "%d %d %d %d", &a, &b, &c, &d);
    if (line[0] == 'D') { Banks[0] = a; Banks[1] = b; Banks[2] = c; Banks[3] = d; }
    if (line[0] == 'T') { levels[0] = a; levels[1] = b; levels[2] = c; }
    if (line[0] == 'G') {
      machine::writeByte(EEPROM_INITIALIZED, EEPROM_MAGIC);
      machine::writeU32(EEPROM_HIGH_SCORE, 0);
      machine::writeU32(EEPROM_REPLAY_1, levels[0]);
      machine::writeU32(EEPROM_REPLAY_2, levels[1]);
      machine::writeU32(EEPROM_REPLAY_3, levels[2]);
      Hercules_Setup(nullptr);
      Run(2000); SetSwitch(1, true); Press(3, 60, 400); Press(2, 60, 1200); SetSwitch(1, false); Run(1500); Coils.clear();
    }
    if (line[0] == 'P') Press(a, b, c);
    if (line[0] == 'S') SetSwitch(a, b);
    if (line[0] == 'R') Run(a);
    if (line[0] == 'Z') {                        // state, for stress.py
      int tasks = 0;
      for (int n = 0; n < MAX_TASKS; n++) tasks += Tasks[n].depth > 0;
      printf("state %d ball %d player %d credits %d score %lu tasks %d\n", MachineState, CurrentBallInPlay,
             CurrentPlayer + 1, Credits, (unsigned long)CurrentScores[CurrentPlayer], tasks);
      fflush(stdout);
    }
    if (line[0] == 'X') {
      int on[64] = {0}, n = 0, seen[2] = {-1, -1};
      for (int t = 0; t < 902; t++) {
        Run(1); n++;
        for (int l = 0; l < 64; l++) on[l] += Lamp[l];
        for (int p = 0; p < 2; p++) if (Visible[p]) seen[p] = Shown[p];
      }
      printf("%d %d |", seen[0], seen[1]);
      for (int l = 0; l < 64; l++) if (on[l] * 100 > n * 25) printf(" %d%s", l, on[l] * 100 < n * 90 ? "*" : "");
      printf(" |");
      for (int k : Coils) printf(" %d", k);
      printf("\n");
      Coils.clear();
    }
  }
}
