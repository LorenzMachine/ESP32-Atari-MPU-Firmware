# ESP32 Atari MPU firmware: Superman

Firmware for the **ESP32 Atari MPU board** by Lorenz Machine Works, a single ESP32-S3-WROOM-1-N16R8 board that replaces the Atari Gen 2 CPU board in Superman (1979). The sketch is in `Superman_S3MPU/`: "S3 MPU" is the project's working name, and the code, file names and version numbers still use it.

**State (2026-12-24):**
- The Superman game runs on the board in a real machine, and games have been played on it (2026-12-17 version).
- This version adds new Wi-Fi names (`LMW-MPU-XXXX`), more settings on the phone page, MPF mode and Hercules. It has been installed on a real board, but not played in a machine yet.
- It uses about 1,000 KB, 31 % of the 3 MB app partition.

**What it is.** A new native hardware layer, the Superman rules ported onto a small game interface, and the music, LED, web and CAN extras.

**MPF mode.** Instead of the Superman game, the board can be the hardware for the Mission Pinball Framework on a PC or Raspberry Pi: see [MPF.md](MPF.md). Not tested on a real board yet.

**Hercules.** The same firmware can be built for Atari Hercules (1979) instead of Superman: see [Hercules](#hercules). Checked against the original ROMs on a PC, not in a machine yet.

**How it works.** It drives the board's hardware directly; there is no emulated 6800 bus. The rules follow the original Superman ROMs and the operation manual.

## Building

**Arduino IDE settings:**
- Board: **ESP32S3 Dev Module**, ESP32 core **2.0.17**.
- Flash Size: 16MB.
- PSRAM: OPI PSRAM.
- USB CDC On Boot: Enabled.
- USB Mode: Hardware CDC and JTAG.
- Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS).
- Library: **Adafruit NeoPixel** (1.15.1 tested).

**With arduino-cli** (it is bundled with Arduino IDE 2). Run it from the `firmware` folder, with Adafruit NeoPixel installed through the Library Manager:

```bash
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc,USBMode=hwcdc" Superman_S3MPU
```

For Hercules, add `--build-property "compiler.cpp.extra_flags=-DGAME=2"`, or set `GAME` in `src/game/Game.h` (the only way in the Arduino IDE).

**Uploading:**
- The first upload goes through the USB-C port. If the port doesn't appear, hold BOOT (SW1), tap RESET (SW2), then release BOOT.
- After that, firmware updates also work from the web page.

The I/O layer uses the 2.x timer API and has a 3.x branch. The audio module uses the legacy `driver/i2s.h`, so it targets core 2.0.17. Core 3.x would need the audio module moved to the new I2S driver.

## Architecture

```
core 1                                         core 0
┌───────────────────────────────┐               ┌──────────────────────────┐
│ loop()  (game context)        │               │ audio task  (I2S, SD)    │
│   console::poll()  ◄──────────┼─ web/USB/J14  │ net task    (Wi-Fi, web) │
│   Superman_Loop()  or bench   │   commands    │ leds task   (RMT x4)     │
│   machine::update()           │               │ can task    (TWAI)       │
│        │ machine:: API        │               └──────────────────────────┘
│        ▼                      │
│ io task  (priority high)      │◄── hardware timer, every 256 us
│   SPI: U4→U5, U8→U9, U6/U7    │──► WDOG_HB toggled from the timer ISR
└───────────────────────────────┘
```

| Folder | Namespace | What it does |
|---|---|---|
| `src/hw` | `io::` | The native hardware layer. `BoardPins.h` holds the GPIO map and the 595/165 bit maps, checked against the schematic netlist. `HwConfig.h` holds the tunables. `IoBus.cpp` holds the I/O task. |
| `src/machine` | `machine::` | **The game interface**: switches, auto-fire, coils, aux outputs, lamps, displays, sound steps, options and settings memory. `Store.cpp` keeps the settings in NVS flash. |
| `src/game` | | `Game.h` (which game is built), `SupermanRules.cpp` and `HerculesRules.cpp` (the rules), `PageNames.h` (switch, lamp and coil names for the phone page), `MusicModes.*`, `LedPorts.*`, and the unchanged `Superman.h` and `AttractLampShow.h`. |
| `src/audio` | `audio::` | I2S to the PCM5102A, the original-sound synth (`synth.*` and `rom_data.*`, unchanged) and two WAV voices from the SD card. |
| `src/mpf` | `mpf::` | MPF mode: the LISY protocol on USB-C, instead of the game rules. See [MPF.md](MPF.md). |
| `src/console` | `console::` | One command channel shared by USB-C, the J14 UART and the web page. Commands run inside `loop()`. |
| `src/net` | `net::` | Wi-Fi hotspot `LMW-MPU-XXXX`, the phone page at http://192.168.4.1 (`WebPage.h`), the JSON API and OTA at `/update`. See "Wi-Fi and the phone page". |
| `src/can` | `canbus::` | TWAI at 500 kbit/s. Sends a provisional lamp, switch and status broadcast. |
| `src/bench` | `bench::` | Bench / first power-up test mode. |

### The I/O task (core 1)

A hardware timer fires every **256 µs**. Eight of these sub-ticks make one 2.048 ms **tick**, the period of the original IRQ. The timer wakes a task pinned to core 1 at high priority. That task is the only code that touches the SPI bus.

| When | What the task does |
|---|---|
| Every sub-tick *s* | Reads switch column *s* through U6. The column address went out on IOBA at the end of sub-tick *s*−1, so it has had about 200 µs to settle (the bus needs about 30 µs). Writes any lamp group that changed. Puts column *s*+1 on IOBA. |
| Sub-tick 0 | **Display:** turns the digits off, does six **three-step row writes** (DD with all ~STB high, then ~STBn low, then ~STBn high), then turns the digit on. **Coils:** runs the coil queue and writes SOL0 (the 4514), the SOLENABLE pulse and one SOL1 refresh. |
| When the on-time is up | Turns the digit off. The on-time is the **display brightness**: 5–85 % of the 2.048 ms slot, 75 % by default. If the off point falls before the next sub-tick, the task waits for it inside the current one, so every percent is a real step. That wait is at most one sub-tick per tick, and `max-subtick` in `STATUS` includes it. |

**J4 writes.** Every J4 write is the **three-latch strobe cycle**:
1. Data and address, with the strobe idle.
2. The strobe active.
3. The strobe idle again.

At 4 MHz SPI each latch takes about 4 µs, so set-up, pulse and hold are each about 4 µs. The 16-bit words are built from tables that follow the 2026-11-08 bit order (`BoardPins.h`).

**Coils.** The coil logic:
- one coil at a time;
- pulse lengths in 2.048 ms ticks, rounded the same way;
- one idle tick between coils;
- SOL0 idle value 1 (0 = SOLDISABLE);
- SOLENABLE high for one tick, never held.

**Switches.** Debounce takes 3 identical reads (4–6 ms). The thumpers and slings fire their coils straight from this task.

**Watchdog and IORESET:**
- The timer ISR toggles WDOG_HB once per tick, but only while the I/O task has checked in within the last 8 ms.
- Once the game starts, `loop()` must also call in within 1 s. If it stops, the task writes SOLDISABLE and the heartbeat stops, so the I/O board goes into reset.
- **No J4 strobe is pulsed until the heartbeat has run for 150 ms** (`HW_IORESET_RELEASE_MS`). Strobes stop the moment it is withheld. This follows DESIGN_NOTES: a CD4099 with R high and its strobe active drives the addressed output.
- When the board comes out of reset, the task sends SOLDISABLE first, rewrites every latch and re-arms the coils if the game had them enabled.

**Power-up order:**
1. J4_OE is high (all four 595s off) and both chains are loaded with idle words.
2. J4_OE goes low. IORESET is still active because the heartbeat hasn't started.
3. The I/O task and timer start.
4. After 150 ms the I/O board is released and the latches are written "off".
5. The game arms the coils with one SOLENABLE pulse.

**Coil overcurrent.** If ~DISABLE drops while the coils are armed, the firmware counts a trip and prints "Coil overcurrent". It won't re-arm sooner than 2 s after a trip. The game re-arms at the next ball, as before.

**Flash writes.** NVS writes stall both cores. Settings are saved 0.4 s after the last change, and only when no coil is energised or queued. The digits are switched off for the write.

### The game interface (`src/machine/Machine.h`)

This is the whole contract between the rules and the board. Every call is non-blocking and takes small integers, so a script VM can bind it as a native-function table.

| Group | Calls |
|---|---|
| Switches | `nextSwitch()`, `switchClosed(n)`, `injectSwitch(n)`, `setAutoFire(list, n, active)` |
| Coils | `pulseCoil(coil, ms, evenIfDisabled)`, `pulseCoilNow()`, `enableCoils()`, `disableCoils()`, `coilsArmed()`, `coilsTripped()` |
| Aux (SOL1) | `setAux(n, on)`, `setFlippers(on)`, `setCoinLockout(accept)` |
| Lamps | `setLamp(n, on)`, `lamp(n)`, `allLampsOff()` |
| Displays | `setScore(player, value, blank, minDigits)`, `setScoreMask()`, `setCredits()`, `setBallInPlay()`, `setMatch()`, `setDigit(row, digit, bcd)`, `blankAllDisplays()`, `setBrightness(%)`, `brightness()` |
| Sound | `playSound(steps, n)` (the original $1800/$1820 register steps), `soundPlaying()`, `stopSound()`, `setSoundLevel(%)` |
| Options | `optionBank(0-3)` returns the raw byte (0 = ON) as the original read it at $2000+bank. All four banks are in flash; `setOptionBank(0-3, raw)` changes one, and `optionsVersion()` changes with it. `nextOptionChange()` reports SW4 flips made while the machine is on (position 1–8, plus `kOptionOn`); the game decides what each position means. |
| Settings | `readByte()`, `writeByte()`, `readU32()`, `writeU32()` (an unset byte reads 0, an unset long reads its default), `factoryReset()` |

### The rules

`SupermanRules.cpp` holds the game. It talks to the hardware only through `machine::` calls:
- Coil pulses are whole multiples of 8 ms (`PUSHES_MS`), as the original timing tables give them.
- The remote-test protocol replies to whoever asked (USB, J14 or web).
- `CLEARBOARDRAM` answers `ERR NO BOARD RAM`, because this board has no 5101.

### Hercules

`HerculesRules.cpp` holds the Hercules rules. They were read from the original game ROM and compared with it running in an emulator: `test/hercules` plays the same shots on both and compares scores, lamps and coils. `python run_test.py` there runs the comparison and `python stress.py` plays random games (both need a C++ compiler; the ROMs are not needed or included).

**Main features:**
- **Bonus:** 1K a step, 49K at most. Each ten (10K, 20K, 30K, 40K) holds the bonus until its own pad is hit; that pad also pays the bonus so far. The bonus is kept from ball to ball.
- **Three rows** (double bonus, extra ball, special): each top lane adds a lamp to its row.
- **Path of Victory:** path start, then path end within 2 seconds. Adds a lamp to every started row and pays 1,000 for each lamp in it. It is the way to collect double bonus, and also extra ball or special.
- **Return lanes / outlanes** light for extra ball / special when their row is full.
- **Spinner:** 100, then 1,000 / 2,000 / 3,000 each time all three top lanes are made.

**Check on a real machine:** names such as "Outlane A", "Bumper 1" and "Pad 10K" come from what the ROM does with each switch, not from a manual. Use the switch, lamp and coil tests on the phone page to match them to the playfield before the first game. The names are in `Hercules.h` and `PageNames.h`.

**Settings:** replay levels start at 100,000 and 200,000 and the high score at 150,000; set your own in self-test. A board that played Superman starts Hercules with these defaults, and the other way round.

**Different from the ROM, on purpose:**
- The very short pulses that keep the lamps warm are left out, as on Superman.
- A light show finishes before the ball ends; the ROM lets it run into the next ball.
- In attract mode the high score shows on player 1's display only.

**Wi-Fi name:** `LMW-MPU-XXXX`, the same as with any other game: it names the board, not the game.

### Music and effects

**Music modes.** Songs and effects play on two mixed voices, so an effect plays *over* the song. Priorities, missing files, saved settings and commands are handled as described below.

**Card layout.** Files are **WAV** (16-bit PCM, mono or stereo, 44.1 or 22.05 kHz):

| File | Plays |
|---|---|
| `/01/001.wav` | Attract |
| `/01/002–006.wav` | Game songs 1–5 |
| `/01/007.wav` | Game over |
| `/01/010–019.wav` | Effects |

**Volume** (Music tab, or `MASTERVOL`, `MUSICVOL`, `SOUNDLEVEL` with 0-100): all three are 0-100 % on an audio taper, like a volume pot (50 % is a quarter of the level). Overall 100 % is a 2x digital boost with a soft limiter; music 67 % matches the old 20 of 30; original sounds 100 % is the original level. The arrows beside each slider step 1 %. Settings saved by older firmware are converted at power-up.

MP3 is not built in: it needs a decoder library. To make a card from MP3s (or WAV, FLAC, OGG...), double-click `tools/convert_sd_card_gui.pyw`: pick the game and a sound profile, browse for a sound beside each event, pick the card, Convert. The files need no special names, and the choices are remembered. **Fill from numbered folder** takes an old music card or files already named 001, 002... The command line, `python tools/convert_sd_card.py <source folder> <card drive>`, still works from numbered files. Both need ffmpeg.

Sound profile 1 is written to `/01` (Mode 1), 2 to `/02` and 3 to `/03`. This firmware only accepts Mode 1 so far (`MUSIC_NUM_MODES` in `MusicModes.h`); when Modes 2 and 3 are switched on, delete the `note` of those profiles in `tools/games/superman.json`.

**Adding a game to the converter:** copy `tools/games/superman.json` to a new `.json` in the same folder and change it. `id` must be different for each game. Each profile has a `folder` (1-99) and a `name`; each event has a `file` number (1-255, the number that game's firmware plays) and a `name`. `group`, `hint`, `mode` and `note` are optional text. The game appears the next time the converter starts; a file with a mistake is skipped and the window says why.

 Music only plays in Mode 1 or above: pick it on the Music tab, or type `MODE 1`. At power-up the serial console lists the WAV files per folder and warns about any MP3s.

**LED ports.** There are four ports (LED1–4 = IO18, 17, 16, 15), each with its own count (up to 300), mode, brightness and colour:
- LED1 defaults to "follow the game", 8 LEDs (the old J6).
- LED2 defaults to "lamp mirror", 64 LEDs in warm white (the old J5). Each LED fades like a bulb.

Commands: `LEDS [port]`, `LEDCOUNT n [port]`, `LEDMODE m [port]`, `LEDBRIGHT b [port]`, `LEDCOLOR rrggbb [port]`.

### Game settings and SW4

The settings can be changed two ways, and the last change wins:
- the **web page** (Game settings panel) or the `SET` command;
- **flipping an SW4 switch** while the machine is on.

The positions SW4 is in at power-up are **ignored**, so a setting made on the web page survives a power cycle even if the switch says otherwise. Only a flip while the machine is on counts (it must stay put for 100 ms). Settings are read whenever no game is running, so a change made during a game applies from the next game; brightness applies at once.

| SW4 | ON | OFF |
|---|---|---|
| 1 | Free play | Credits |
| 2 | 5 balls | 3 balls |
| 3 | Extra balls awarded | 30,000 points instead of each extra ball |
| 4 | Match on | Match off |
| 5 | High score to date on | Off |
| 6 | Wi-Fi on | Wi-Fi off (handled by the sketch, saved) |
| 7 | Unassigned (a flip is logged, nothing changes) | |
| 8 | Any flip, either way, resets the high score to date | |

Each flip is printed on the console and in the web page log, for example `SW4 2: 5 balls`.

Settings that have no switch are changed on the phone page's Settings tab or with `SET`: maximum credits (20), special award (replay), SUPERMAN value (50,000), coinage for each chute (1 coin 1 credit) and high-score replays (2). `OPTA`–`OPTD` still change everything as raw bytes.

On Hercules two option bits do double duty, as in the original ROM: a maximum above 20 credits also puts out the lit extra ball and special lanes at the end of each ball, and a special award of extra ball or 60,000 makes replay scores give an extra ball. The page offers 5–20 credits there and says so beside those two awards.

### Wi-Fi and the phone page

**The hotspot** is `LMW-MPU-XXXX`, where XXXX is the end of the board's MAC address, so two machines in one room don't clash. The page is at http://192.168.4.1. If home Wi-Fi is set, it is also at http://lmw-mpu-xxxx.local on the home network. Every LMW board is named `LMW-<type>-XXXX` (`MPU`, `DRP` drop targets, `DMD`...), and the Pinball Remote app finds any name that starts with `LMW-`.

**First connection.** A new board's hotspot uses the factory password `lmwpinball`, and the page shows only a setup screen. The owner chooses one of:
- **their own password** (8–63 characters), or
- **an open hotspot**, after ticking that they accept a warning. The warning says anyone in range can fire coils, change settings, clear audits and install firmware.

Until the owner chooses, every other API call answers `ERR SETUP`. The choice is saved in the settings store (200–266; 270 is the MPF mode). The Settings tab can change it later.

**Wi-Fi off and recovery:**
- **SW4-6** is the Wi-Fi switch: ON = Wi-Fi on, OFF = Wi-Fi off. It is the only SW4 position whose position counts at all times, power-up included. The other positions act only when flipped while the machine is on (OFF sets the OFF value, ON the ON value), so a setting changed on the phone page stays until that switch is flipped again.
- **Forgot the password?** Hold the board's **TEST button (SW3) for 10 seconds** while it is running. The Wi-Fi goes back to first-time setup; SW4-6 must be ON for it to run. Holding TEST at power-up still gives bench mode; that press doesn't count towards the 10 s.

**The page** (`src/net/WebPage.h`) is the board's phone page. Its tabs:
- Switches, Coils, Lamps and Displays (these need test mode);
- **Settings**: game settings, display brightness, the SW4 table, Wi-Fi password, home Wi-Fi and a message log;
- Sound (music modes);
- LEDs (all four ports);
- Audits (with resets);
- Update (firmware `.bin`).

It works the same in a phone browser (iPhone) and in the Android app ([PinballRemote](https://github.com/LorenzMachine/PinballRemote)). Inside the app, the page tells the app about password changes so the app can reconnect.

**API** (all JSON; everything except `/`, `/api/info` and `/api/wifi` answers 403 `{"setup":true}` until setup is done):

| Call | Answer |
|---|---|
| `GET /api/info` | `ssid`, `host`, `setup`, `open`, `home`, `homeOk`, `homeIp`, `version` |
| `POST /api/wifi` | `mode=password&pw=…`, `mode=open&accept=1`, or `mode=home&ssid=…&pw=…` → `ok`, `message` |
| `GET /api/cmd?c=…` | Any console command → `reply` (first line), `text` (all of it) |
| `GET /api/state[?since=n]` | `link`, `mode`, `lamps`, `switches`, `flags`, switch `events` and other `log` lines since cursor `n`, and the new cursor `seq` |
| `GET /api/audits` | `ok`, `values` |
| `POST /update` | Firmware upload (field `fw`) → `ok`, `message`; the board restarts |

**Updating over Wi-Fi from a PC:** put the board on home Wi-Fi (Settings > Home Wi-Fi), then run `tools/ota_update.ps1 -Board lmw-mpu-xxxx.local` (or the board's IP). It builds the firmware, checks the board answers, uploads it to `/update` and waits for the restart. `-NoBuild` sends the last build again. Only from attract mode.

**Limits:**
- The password protects the hotspot only.
- On home Wi-Fi, anyone on that network can open the page. Only set up home Wi-Fi on a network you trust.
- The page uses plain HTTP.

### Console commands (USB-C 115200, J14 UART, web page)

| Command | What it does |
|---|---|
| Game remote-test protocol | Same as before: `HELLO`, `STATE`, `TEST 1/0`, `LAMP`, `LAMPS`, `COIL`, `FLIP`, `LOCKOUT`, `DISP`, `DISPALL`, `AUDITS`, `RESETHS`, `CLEARAUDITS`, `CLEARSETTINGS`, the music commands and the LED commands. |
| Settings (any state) | `SETTINGS` lists them. `SET FREEPLAY 0/1`, `SET BALLS 3/5`, `SET EXTRABALL 0/1` (0 = 30,000 points), `SET MATCH 0/1`, `SET HSTD 0/1`, `SET BRIGHT 5-85`, `SET MAXCREDITS 5-40` (in fives), `SET SPECIAL REPLAY/EXTRABALL/50000/60000`, `SET SUPERMAN 30000/50000` (Superman only), `SET COINLEFT` and `SET COINRIGHT` as coins/credits (`2/1`, or `1/1` to `1/15`), `SET HSREPLAYS 1-3`. `RESETHS` resets the high score. |
| Board | `STATUS` (I/O timing, coil state, SW4, option banks, audio, SD, Wi-Fi, CAN), `BENCH`, `OPTA`–`OPTD [hex]` (option banks, raw, 0 = ON; used from the next game), `WIFI <ssid> <password>` (home Wi-Fi, applied at once), `APPASS <password>`, `APOPEN`, `APRESET` (hotspot password, open, back to first-time setup), `MPF 0\|1` (MPF mode off or on, restarts), `RESTART` |

## Bench test mode

You get bench mode in three ways:
- hold the board's **TEST button (SW3, ~TEST)** while powering up;
- type `BENCH` in attract;
- it starts by itself if the I/O layer fails to start.

In bench mode the game doesn't run, and **the coils stay disarmed until `ARM`**.

When bench mode starts, every display shows its row number (`DISPID`), and the switch monitor prints every change.

| Command | Test |
|---|---|
| `STATUS`, `RAW` | Timing and state; raw 165 reads, SW4 positions, ~TEST and ~DISABLE |
| `SW` | Switch monitor on/off (prints switch number, column and SD row) |
| `LAMP n 0/1`, `LAMPS 0/1`, `GROUP g hh`, `LAMPWALK` | Lamps; LAMPWALK lights one at a time, 0.5 s each, with the number on the credit display |
| `ARM`, `DISARM`, `COIL n ms`, `COILWALK`, `SOL1 n 0/1` | Coils (4–15, 10–200 ms) and the SOL1 outputs |
| `DISP row dddddd`, `DISPALL d`, `DISPID`, `DISPCOUNT`, `DISPWALK` | Displays; DISPWALK walks an 8 left to right to check the DIG1–6 order |
| `TONE`, `SOUNDLEVEL n` | The 1,000-point tick through the DAC |
| `HB 0` / `HB 1` | Withhold or restart the heartbeat: IORESET should go active about 100 ms after `HB 0` |
| `STOP`, `EXIT` | Stop a walk; restart into the game |

## First power-up checklist

Work through these in order. Steps 1–5 are on the bench with no machine, powered from USB-C. Pull the coil fuses until step 10.

1. **USB only, no ribbons.**
   - The serial monitor (115200) should show `S3 MPU firmware` and `Init 0x0`.
   - `Init 0x1` means the I/O layer didn't start.
   - The board comes up in bench mode if `Init` reports an I/O failure. Otherwise type `BENCH`.
   - `STATUS` should show ticks rising, overruns at 0 or close to it, and `max-subtick` well under 256 µs.
2. **Heartbeat and IORESET (scope).**
   - WDOG_HB (IO11) should be a 244 Hz square wave (toggling every 2.048 ms).
   - J4-16 should be **high (I/O board in reset) at power-up and during flashing**, and go low about 150 ms after start-up.
   - `HB 0` should take it high within about 100 ms. Measure that time, and the release time against `HW_IORESET_RELEASE_MS`.
3. **Inputs.**
   - `RAW` with nothing plugged in should read `raw U6:U7 FFxx`: all switch rows open, ~DISABLE high, ~TEST high.
   - Flip each **SW4** position. Exactly the matching position number must appear in "SW4 ON positions" (bench mode only shows them; it doesn't change settings). This checks the U7 bit order and the SPI-mode-0 timing of the 165s; if every position is off by one, the 165 sampling edge is wrong.
   - Hold **SW3**: `~TEST pressed`.
4. **J4 outputs (scope or logic analyser on J4, no I/O board).**
   - During `LAMPWALK`, IOLAMPWR (J4-17) pulses low about 4 µs per write, with IOBA0–2 and IOBD0–7 stable about 4 µs either side.
   - IOSOLWR0 (J4-34) pulses high every 2 ms (SOL0 refresh).
   - IOSOLWR1 (J4-30) pulses low.
   - LED2 blinks at about 1 Hz.
5. **Displays (J2) without the machine.**
   - Each DIGIT line should repeat every 12.3 ms (6 × 2.048 ms) and be on for about 1.5 ms (75 % of its 2.048 ms slot, the default brightness).
   - ~STB1–6 should each pulse low once per digit.
6. **Plug in J2 and J4, machine power on, coil fuses out.**
   - `DISPID`: row n shows n. Players should be rows 1–4 and the credit/ball display row 5.
   - `DISPWALK`: the 8 should move left to right. If it's mirrored, set `HW_DISPLAY_DIGITS_REVERSED 1`.
   - Check the brightness against an original board and set it with `SET BRIGHT` or the web page slider (5–85 %, default 75). If 75 % isn't right as a default, change `HW_DIGIT_DUTY_DEFAULT` in `HwConfig.h`.
7. **Switches.** With the monitor on, press one switch in each column and compare the number against the coin-door label. Check the 50-point and sling switches, which were inferred from pin order (VERIFY in `Superman.h`).
8. **Lamps.**
   - `LAMPWALK` should light each lamp once, with its number on the credit display.
   - If every lamp is inverted, set `HW_LAMP_INVERT 1`.
9. **Sound.**
   - `TONE` should give the 1,000-point tick on the speaker.
   - If it is too quiet or distorted, adjust R10/R11 or `SOUNDLEVEL`.
10. **Coils (fuses back in).**
    - Type `ARM`. `RAW` should then show `~DISABLE high (coils armed)`.
    - `COIL 15 40` should fire the outhole kicker.
    - `COILWALK` fires each coil, 30 ms each.
    - `HB 0` should drop `~DISABLE` (I/O board reset).
11. **Game.**
    - Type `EXIT`.
    - Attract should start (lamp show, scores alternating with the high score).
    - Coin, start, play a ball. Check the thumpers and slings (fired from the I/O task), drop-target reset, eject and the outhole serve.
12. **Settings.**
    - Change a replay level in self-test, then power-cycle. It should be kept.
    - In attract, flip SW4-1: the console prints `SW4 1: free play` and the credit display shows 1. Power-cycle with the switch left where it is: free play is kept. Turn it off on the web page, power-cycle again: credits are kept.
    - Flip SW4-8: the high score goes to 0.
    - Watch `STATUS` overruns while settings save: each NVS write stalls the I/O task briefly.
13. **Web page and Wi-Fi.**
    - Join Wi-Fi `LMW-MPU-XXXX` (password `lmwpinball`) and open http://192.168.4.1. The setup screen should appear. Set a password; the hotspot restarts, and you rejoin with the new password.
    - Try Start test mode, the lamp and switch grids, the Settings tab and an LED port.
    - Flip SW4-6 OFF: the hotspot disappears. Flip it ON: it comes back.
    - Hold TEST for 10 s: the console prints "Wi-Fi back to first-time setup", and the setup screen returns.
    - Android: install the app ([PinballRemote](https://github.com/LorenzMachine/PinballRemote)), tap Connect, and pick the machine. Change the password on the page; the app should reconnect by itself.
14. **Music, LEDs, CAN (optional).**
    - SD card with `/01/*.wav` in FAT32, then `MODE 1`.
    - LED strip on LED1 with `LEDMODE 4` (test chase).
    - `STATUS` shows the CAN state ("running" with a second node, otherwise it retries quietly).

## Points in DESIGN_NOTES that were ambiguous

Each point says how the firmware resolved it. "Netlist" means the netlist exported from `S3 MPU.kicad_sch` with kicad-cli on 2026-11-10 (read-only).

1. **GPIO numbers disagree inside DESIGN_NOTES.**
   - The prose says WDOG_HB is IO47 (IORESET section), IN_LOAD is IO14 (J4 inputs) and the WS2812 data lines are IO38–41.
   - The 2026-11-08 pin table says WDOG_HB is IO11, IN_LOAD IO38, LED1–4 IO18/17/16/15, I2S DOUT IO47 and XSMT IO14.
   - **The firmware uses the table; the netlist confirms it.**
2. **U7 (SW4) bit order.** Settled on 2026-11-27: D0-D7 = OPT5, 6, 7, 8, 1, 2, 3, 4, where OPTn is switch n counted from the top (`kU7BitOpt` in `BoardPins.h`).
3. **"Put the column on U5" (switch reads).** Since the 11-08 re-order, IOBA0–2 are on **U4** (QC, QB, QA). The firmware drives them there.
4. **SW4 position 7 / factory reset.** Resolved by the user on 2026-11-10: SW4 no longer mirrors the original option bank A. Its positions have new meanings (see "Game settings and SW4"), position 7 is unassigned and there is no factory-reset switch. `CLEARSETTINGS` clears the game memory from the console.
5. *(Withdrawn: it was about the position-7 factory reset.)*
6. **Factory values of the option banks** are not given. The firmware uses A = 03, B = 00, C = 02, D = 02 (raw), which match the game's own starting values:
   - 20 credits maximum, 3 balls, special = replay, match on;
   - SUPERMAN worth 50,000;
   - the extra-ball award is an extra ball;
   - 1 coin, 1 credit on both chutes;
   - high score on, with 2 replays.

   Check these against the manual's factory-settings table.
7. **TP1 on ~TEST.** The netlist has ~TEST on **SW3** (a button to GND), RN3 and U6 D6, with no TP1. Bench mode uses SW3 held at power-up.
8. **IORESET release time.**
   - The notes give the assert delay (about 100 ms after the IRQ stops) but not how long the C8/D3/C9 pump takes to release IORESET after the heartbeat starts.
   - The firmware waits 150 ms before any strobe (`HW_IORESET_RELEASE_MS`). Measure it.
9. **"About 75 % digit on-time"** is not defined against anything. The firmware's default lights each digit for 75 % of its 2.048 ms slot, which is 12.5 % overall duty per digit; the brightness setting moves it between 5 % and 85 %.
10. **Display row and digit order** (players on ~STB1–4, credit/ball on ~STB5, DIG1 = leftmost) is an assumption marked VERIFY. The notes don't confirm it.
11. **SD card-detect polarity.**
    - The netlist shows DET_A to IO1 and DET_B to GND, so the firmware assumes low = card.
    - It tries a mount at power-up whatever the detect line reads, and uses the line only for insert and remove.
12. **PCM5102A strapping** isn't in the notes. The netlist shows SCK and FMT on GND, so the firmware sends standard I2S with BCK = 64 fs (32-bit slots) for the internal PLL.
13. **165 read timing** isn't specified. SPI mode 0 samples U6 Q7 on the same edge the 165 shifts on; this relies on its propagation delay. Step 3 of the checklist checks it.
14. **CAN.** The notes give no bit rate or protocol. The firmware uses a provisional 500 kbit/s and IDs 0x100–0x102 (`CanBus.h`).
15. **"Don't re-arm in a fast loop"** after an overcurrent trip. The firmware leaves at least 2 s between a trip and the next arm.
16. **Flash writes are not covered by the notes.**
    - NVS writes disable the caches on both cores, which freezes the I/O task and the heartbeat ISR.
    - Writes are kept short and only happen with no coil active and the digits dark.
    - A long NVS page erase could still let IORESET fire, which flickers the lamps off and on and re-arms the coils. Check `overruns` on the bench.
17. **J1** is a Mini-Fit Jr 2×4 in the J1 section, but the Interfaces table still says Molex 10-18-1090 3×3 (no firmware impact).
18. **The Firmware section of DESIGN_NOTES** still describes the old "virtual bus" plan. This firmware replaces that plan; the section should be updated.
19. **An unplugged J4 ribbon reads as "coils armed",** because the ~DISABLE pull-up reads high. The firmware can't tell an unplugged I/O board from an armed one.

## Not done yet

- **Home-network security.** The page has no login of its own, so anyone on a home network the board has joined can use it.
- **Audio formats and modes.** MP3 decoding and further music modes or rule sets are not built in.
- **Script VM.** The `machine::` interface is ready for one, but none is wired in.
- **Arduino core 3.x.** The audio module needs moving to the new I2S driver.

## Licence

This firmware is free software, released under the **GNU General Public License v3** (see `LICENSE`).
It has to be: its game code is ported from RPU (Retro Pin Upgrade, by Dick Hamill), which is GPLv3.

What that means in practice:
- Anyone may use, study, change and share it, including on boards they build or sell.
- Anyone who distributes it, changed or not, in source or on a board, must pass the same rights on: GPLv3, with the source code available.
- Boards sold with this firmware must let their owners install changed firmware (the web Update page does this). Don't lock the boards against it.

The licence covers the code only. **"LMW" and the LMW logo are trademarks of LMW** and are not licensed by it: a changed or cloned board must not be sold under that name or logo.

Atari, Superman and the original game's ROM code, sounds and artwork belong to their owners. The game ROMs are not included. To recreate the original sounds, the firmware does contain the 512-byte waveform table from the original sound PROM (`src/audio/rom_data.cpp`) and register sequences measured from the original game; the GPL doesn't cover that original material.

**The LMW font** (`tools/LMW-Regular.ttf`, used by the SD card converter window) belongs to LMW, all rights reserved, and isn't covered by the GPL; see `tools/LMW-FONT-LICENSE.txt`.

**No music is included.** The board plays WAV files from an SD card the owner fills with their own music; `tools/convert_sd_card.py` (or the window version, `convert_sd_card_gui.pyw`) makes that card.
