/**************************************************************************
    Superman_S3MPU.ino - Atari Superman (1979) on the S3 MPU board
    (single ESP32-S3-WROOM-1-N16R8 replacing the Atari Gen 2 CPU board).

    Plays Superman (1979) or Hercules (1979): pick the game in
    src/game/Game.h.

    Layers (see README.md):
      src/hw       io::      native hardware layer, I/O task on core 1
      src/machine  machine:: the game interface (+ settings store)
      src/game     the game rules, music modes and LED ports
      src/audio    audio::   I2S synth + SD WAV voices, core 0
      src/mpf      mpf::     Mission Pinball Framework mode (instead of src/game)
      src/net, src/can, src/console, src/bench

    Board: ESP32S3 Dev Module, Flash 16 MB, PSRAM OPI, USB CDC on boot,
    partition "16M Flash (3MB APP/9.9MB FATFS)". Library: Adafruit NeoPixel.

    Released under the GNU General Public License v3.
 **************************************************************************/
#include "src/machine/Machine.h"
#include "src/hw/IoBus.h"
#include "src/console/Console.h"
#include "src/game/Game.h"
#include "src/bench/BenchTest.h"
#include "src/net/Net.h"
#include "src/can/CanBus.h"
#include "src/machine/Store.h"
#include "src/mpf/MpfLink.h"
#include "src/game/MusicModes.h"
#include "soc/rtc_cntl_reg.h"

static bool BenchMode = false;
static bool OtaHold = false;

// ------------------------------------------------------------------------
// Machine mode (settings store 270): the built-in game (default) or MPF, where a PC
// or Raspberry Pi runs the game over USB-C (src/mpf, MPF.md). Changed with
// the command MPF 0|1 or on the web page; the board restarts into it.
// ------------------------------------------------------------------------
#define EE_MACHINE_MODE   270
#define MACHINE_MODE_MPF  0x4D

static bool MpfMode = false;
static uint32_t RestartAt = 0;

// Windows and MPF set the port's DTR/RTS lines in combinations the chip's
// USB port takes as "reset". MPF mode ignores them; the price is that a USB
// firmware upload then needs the BOOT and RESET buttons.
static void SetUsbLineReset(bool allowed) {
  if (allowed) REG_CLR_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_USB_RESET_DISABLE);
  else REG_SET_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_USB_RESET_DISABLE);
}

// A game is being played, or MPF is running the machine
static bool MachineBusy() { return MpfMode ? mpf::hostAlive() : Game_Running(); }

// ------------------------------------------------------------------------
// Wi-Fi settings (settings store 200-266, outside the game's areas)
//   SW4-6 position: ON = Wi-Fi on, OFF = Wi-Fi off (always, power-up included)
//   TEST button (SW3) held 10 s while running: back to first-time setup
// ------------------------------------------------------------------------
#define EE_WIFI_MAGIC     200
#define EE_WIFI_ON        201
#define EE_WIFI_SECURITY  202
#define EE_WIFI_PASSWORD  203     // 64 bytes, 0-terminated
#define WIFI_MAGIC        0xA5
#define WIFI_RESET_HOLD_MS 10000

static net::WifiConfig WifiCfg;

// Wi-Fi follows SW4-6 at all times (ON = on), power-up included. It is the
// only SW4 position whose position counts; the others act on flips only.
static bool WifiSwitchOn() { return (machine::optionSwitches() & (1 << 5)) != 0; }

static void LoadWifiConfig() {
  memset(&WifiCfg, 0, sizeof(WifiCfg));
  WifiCfg.enabled = WifiSwitchOn();
  WifiCfg.security = net::kSecuritySetup;
  if (store::read(EE_WIFI_MAGIC) != WIFI_MAGIC) return;
  WifiCfg.security = store::read(EE_WIFI_SECURITY);
  for (uint8_t i = 0; i < sizeof(WifiCfg.apPassword) - 1; i++) WifiCfg.apPassword[i] = (char)store::read(EE_WIFI_PASSWORD + i);
  WifiCfg.apPassword[sizeof(WifiCfg.apPassword) - 1] = 0;
  if (WifiCfg.security > net::kSecurityOpen ||
      (WifiCfg.security == net::kSecurityPassword && !net::validPassword(WifiCfg.apPassword))) {
    WifiCfg.security = net::kSecuritySetup;
  }
}

static void SaveWifiConfig() {
  store::write(EE_WIFI_ON, WifiCfg.enabled ? 1 : 0);
  store::write(EE_WIFI_SECURITY, WifiCfg.security);
  for (uint8_t i = 0; i < sizeof(WifiCfg.apPassword); i++) store::write(EE_WIFI_PASSWORD + i, (uint8_t)WifiCfg.apPassword[i]);
  store::write(EE_WIFI_MAGIC, WIFI_MAGIC);
  net::configure(WifiCfg);
}

static void SetWifiOn(bool on, const char *why) {
  WifiCfg.enabled = on;
  SaveWifiConfig();
  console::eventf("Wi-Fi %s (%s)", on ? "on" : "off", why);
}

static void ResetWifiSecurity() {
  WifiCfg.enabled = WifiSwitchOn();
  WifiCfg.security = net::kSecuritySetup;
  memset(WifiCfg.apPassword, 0, sizeof(WifiCfg.apPassword));
  SaveWifiConfig();
  console::eventf("Wi-Fi back to first-time setup: %s, password %s", net::apSsid(), net::kFactoryPassword);
}

// SW4-6 belongs to the board, not the game
static bool BoardOptionSwitch(uint8_t event) {
  if ((event & 0x0F) != 6) return false;
  SetWifiOn((event & machine::kOptionOn) != 0, "SW4-6");
  return true;
}

// TEST button held 10 s (a press that starts after power-up, so holding it
// for bench mode at power-up doesn't count)
static void WatchWifiResetButton(uint32_t now) {
  static bool released = false;
  static uint32_t pressedAt = 0;
  bool pressed = io::testButton();
  if (!pressed) {
    released = true;
    pressedAt = 0;
    return;
  }
  if (!released) return;
  if (!pressedAt) pressedAt = now ? now : 1;
  else if ((now - pressedAt) >= WIFI_RESET_HOLD_MS) {
    released = false;                              // once per press
    ResetWifiSecurity();
  }
}

// One command line from USB, J14 or the web page (runs in loop())
static void HandleLine(char *line, Print &out) {
  // board-level commands, any mode
  if (!strncmp(line, "STATUS", 6) && (line[6] == 0 || line[6] == ' ') && !BenchMode) {
    machine::printStatus(out);
    net::printStatus(out);
    canbus::printStatus(out);
    if (MpfMode) mpf::printStatus(out);
    return;
  }
  if (!strncmp(line, "MPF", 3) && (line[3] == 0 || line[3] == ' ')) {
    if (line[3] == 0) {
      if (MpfMode) mpf::printStatus(out);
      else out.println(F("MPF mode is off (MPF 1 turns it on)"));
      return;
    }
    bool on = atoi(line + 4) != 0;
    if (on != MpfMode) {
      if (!MpfMode && Game_Running()) {
        out.println(F("ERR GAME IN PROGRESS"));
        return;
      }
      store::write(EE_MACHINE_MODE, on ? MACHINE_MODE_MPF : 0);
      store::flushNow();
      RestartAt = millis() + 500;                // from loop(), so the web page gets its reply
    }
    out.println(F("OK"));
    return;
  }
  if (MpfMode && !strcmp(line, "STATE")) {
    mpf::printState(out);
    return;
  }
  if (MpfMode && !strcmp(line, "BENCH")) {
    out.println(F("ERR MPF MODE"));
    return;
  }
  if (!strcmp(line, "BENCH")) {
    if (Game_Running()) {
      out.println(F("ERR GAME IN PROGRESS"));
      return;
    }
    if (!BenchMode) {
      char leave[] = "TEST 0";
      Game_Command(leave, out);              // leave remote test if in it
      BenchMode = true;
      bench::begin();
    }
    out.println(F("OK"));
    return;
  }
  if (!strncmp(line, "WIFI", 4) && (line[4] == 0 || line[4] == ' ')) {
    if (Game_Running()) {
      out.println(F("ERR GAME IN PROGRESS"));
      return;
    }
    strtok(line, " ");
    char *ssid = strtok(nullptr, " ");
    char *pass = strtok(nullptr, " ");
    net::setHomeWifi(ssid ? ssid : "", pass ? pass : "");
    net::configure(WifiCfg);                     // restart Wi-Fi to use it
    out.println(F("OK"));
    return;
  }
  // Hotspot security (the page's setup screen and Settings tab use these)
  if (!strncmp(line, "APPASS ", 7)) {
    const char *pw = line + 7;
    if (!net::validPassword(pw)) {
      out.println(F("ERR PASSWORD (8-63 characters)"));
      return;
    }
    WifiCfg.security = net::kSecurityPassword;
    memset(WifiCfg.apPassword, 0, sizeof(WifiCfg.apPassword));
    strncpy(WifiCfg.apPassword, pw, sizeof(WifiCfg.apPassword) - 1);
    SaveWifiConfig();
    console::event("Wi-Fi password changed");
    out.println(F("OK"));
    return;
  }
  if (!strcmp(line, "APOPEN")) {
    WifiCfg.security = net::kSecurityOpen;
    memset(WifiCfg.apPassword, 0, sizeof(WifiCfg.apPassword));
    SaveWifiConfig();
    console::event("Wi-Fi hotspot set to open (no password)");
    out.println(F("OK"));
    return;
  }
  if (!strcmp(line, "APRESET")) {
    ResetWifiSecurity();
    out.println(F("OK"));
    return;
  }
  if (!strncmp(line, "WIFIPOWER ", 10)) {
    out.println(F("ERR Wi-Fi follows SW4-6"));   // the switch position always decides
    return;
  }
  if (!strncmp(line, "OPT", 3) && line[3] >= 'A' && line[3] <= 'D' && (line[4] == 0 || line[4] == ' ')) {
    // OPTA-OPTD [hex]: raw option banks (0 = ON), used from the next game.
    // SET / SETTINGS (game commands) are the friendly way.
    uint8_t bank = line[3] - 'A';
    char *arg = strchr(line, ' ');
    if (arg) machine::setOptionBank(bank, (uint8_t)strtoul(arg + 1, nullptr, 16));
    out.printf("OPT%c %02X\n", line[3], machine::optionBank(bank));
    return;
  }
  if (!strncmp(line, "OTA", 3) && (line[3] == 0 || line[3] == ' ')) {
    // from the web page before a firmware upload: coils off, I/O board in reset
    bool on = line[3] == 0 || atoi(line + 4) != 0;
    OtaHold = on;
    if (on) {
      machine::disableCoils();
      machine::allLampsOff();
      store::flushNow();
    }
    io::holdIoReset(on);
    out.println(F("OK"));
    return;
  }
  if (!strcmp(line, "RESTART")) {
    store::flushNow();
    out.println(F("OK"));
    delay(100);
    ESP.restart();
  }
  if (BenchMode) bench::command(line, out);
  else if (MpfMode) out.println(F("ERR MPF MODE"));
  else Game_Command(line, out);
}

static void GameEvent(const char *line) { console::event(line); }

static char ModeLetter() {
  if (BenchMode) return 'B';
  if (MpfMode) return 'M';
  return Game_Running() ? 'G' : 'A';
}

void setup() {
  store::begin();
  MpfMode = store::read(EE_MACHINE_MODE) == MACHINE_MODE_MPF;
  SetUsbLineReset(!MpfMode);
  if (MpfMode) {
    // The USB driver drops bytes when its buffer is full, and MPF sends its
    // whole set-up in one go
    Serial.setRxBufferSize(8192);
    Serial.setTxBufferSize(1024);
    console::setUsbText(false);
  }
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);          // never stall the game when no USB host reads
#endif
  delay(300);
  console::usb().println(F("\nS3 MPU firmware"));

  uint32_t init = machine::begin();
  console::begin();
  console::usb().printf("Init 0x%lX\n", (unsigned long)init);
  if (init & machine::kInitIoFailed) console::usb().println(F("I/O layer did not start (timer, SPI or IORESET release)"));
  if (init & machine::kInitAudioFailed) console::usb().println(F("I2S audio did not start"));

  console::setHandler(HandleLine);
  LoadWifiConfig();
  machine::setOptionHook(BoardOptionSwitch);
  net::begin(MachineBusy, WifiCfg);
  if (!WifiCfg.enabled) console::usb().println(F("Wi-Fi is off (SW4-6 is OFF; switch it ON to turn it on)"));
  canbus::begin(ModeLetter);

  BenchMode = bench::requestedAtPowerUp() || (init & machine::kInitIoFailed);
  if (BenchMode) {
    if (MpfMode) {                               // bench mode is text on USB again
      MpfMode = false;
      SetUsbLineReset(true);
      console::setUsbText(true);
    }
    bench::begin();
  } else if (MpfMode) {
    Music_Begin();                               // only for the saved sound levels
    mpf::begin(Serial, Game_PlaySound, kGameSounds);
    Serial.setTxTimeoutMs(50);                   // replies must not be dropped
    console::event("MPF mode: waiting for MPF on the USB port");
  } else {
    Game_Setup(GameEvent);
  }
  io::requireLoopAlive(true);
  enableLoopWDT();
}

void loop() {
  uint32_t now = millis();
  console::poll();
  if (!OtaHold) {
    if (BenchMode) bench::loop();
    else if (MpfMode) mpf::poll(now);
    else Game_Loop();
  }
  machine::update(now);
  if (RestartAt && (int32_t)(now - RestartAt) >= 0) {
    machine::disableCoils();
    delay(10);
    ESP.restart();
  }
  WatchWifiResetButton(now);
}
