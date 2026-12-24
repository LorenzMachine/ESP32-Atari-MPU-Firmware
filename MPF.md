# MPF mode

In MPF mode the board is the hardware for the [Mission Pinball Framework](https://missionpinball.org): MPF runs the rules on a PC or Raspberry Pi, connected to the board's USB-C port, and the built-in game is off. The board speaks LISY, a protocol MPF supports out of the box, so MPF needs no plug-in.

**State (2026-12-23):** tested on a PC only. The real MPF 0.57.6 played the starter project into its third ball against the real firmware code and a simulated I/O board. It has not run on a real board yet: do the bench check below first.

## Switching modes

- **Web page:** Settings > Mission Pinball (MPF).
- **Command:** `MPF 1` or `MPF 0`, from the web page, the J14 UART, or USB while the built-in game runs. `MPF` alone shows the state.

The board restarts and remembers the mode. In MPF mode the USB-C port carries no text, so switch back from the web page (SW4-6 ON turns Wi-Fi on) or J14. Holding TEST at power-up still starts bench mode, with text on USB.

**USB firmware uploads in MPF mode:** the board ignores the port's reset lines, because MPF and Windows can set them in the combination that holds the chip in reset. Hold BOOT, tap RESET, release BOOT, then upload. Updates from the web page work as usual while MPF isn't running.

## Starting MPF

```
pip install mpf
cd mpf/superman_starter
mpf -b
```

Set `port` in `config/config.yaml` first: `COMx` on Windows, `/dev/ttyACM0` on Linux. `-b` runs without a screen. Keep `disable_dtr: false`.

At start-up MPF warns that 16 switches "do not exist in platform" (6, 7, 14, 15, ...). That is normal: the Atari switch matrix has only six rows.

## Numbers

| MPF device | Numbers | Notes |
|---|---|---|
| Switch | 0-63 | The self-test numbers on the coin door label |
| Switch | 64 | TEST button on the board |
| Coil | 4-15 | The K numbers. Pulse only, 1-255 ms, one at a time |
| Coil | 16-22 | SOL1 outputs 0-6, can be held on (`allow_enable: true`). 16 = flipper relay, 17 = coin lockout (on = coins accepted) |
| Light | 0-63 | The DS numbers. On/off |
| Coil | 100-163 | Lamp 0-63 used as a coil |
| Segment display | 0-3, 4 | Players 1-4, status. `size: 6`, `update_method: stack` |
| Sound | 1-8 on track 1 | The original sounds: tick, thump, sling, blip, rise, letter, tilt, lit drop target |
| Sound file | track 1 effects, track 2 music | WAV on the microSD card, for example `01/002.wav`. Looping works |

## Limits

- The I/O board drives one decoded coil at a time. Pulses wait their turn; holding, dimming and flipper rules aren't possible. `enable` on coils 4-15 gives one pulse.
- Autofire works on coils 4-15 with normally open switches, one switch per coil.
- The flipper buttons are wired to the flippers through the relay, so MPF can only turn both on or off.
- The WS2812 LED ports stay dark in MPF mode.

## Safety

- The coils are armed, and coils 16-22 driven, only while MPF sends its watchdog (every 0.5 s). After 1.5 s without one, everything is switched off. If the same MPF session carries on, the outputs come back.
- After an overcurrent trip the coils are armed again after 2 s, three times at most. Then they stay off until MPF restarts.
- An unknown command switches the outputs off until MPF restarts.

## Bench check before the machine

1. Disconnect the coil supply. Switch to MPF mode and start the starter project. The web page must show "MPF mode" and its log "MPF connected".
2. Close a few switches by hand and watch them in MPF's text display.
3. Pull the USB plug. Within 2 seconds the log must show "MPF stopped answering" and the flipper relay must drop.
4. Plug it back in and restart MPF. It must connect without the board needing a reset.
5. Reconnect the coil supply and try one game with a hand on the power switch.
