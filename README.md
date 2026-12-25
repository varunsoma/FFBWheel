# FFBWheel — DIY Force Feedback Steering Wheel

Open-source firmware for a direct-drive FFB steering wheel built on the **STM32F411 Black Pill**.  
Appears in Windows as **FFB Steering Wheel** (DirectInput HID + CDC COM port for configuration).

> **Status:** Firmware **v4.0**. Developed on STM32F411CEU6 (Black Pill) with BTS7960 motor driver and 775 DC motor.  
> The v4 USB force-feedback layer is verified by simulation (see [Testing](#testing)); confirmation on a wheel with DirectInput games is still in progress — if Windows does not list the wheel as force-feedback capable, run `tools/di_probe.ps1` and open an issue with its output.

---

## What's New in V4

- **Standard USB PID force-feedback descriptor** — rebuilt field-for-field on the vJoy descriptor that DirectInput accepts:
  physical ranges on every PID field, Pool / Block Free / Ramp reports, all 11 standard effect types
- **More effects** — Ramp, Sawtooth Up and Sawtooth Down added (now Constant, Ramp, Square, Sine, Triangle, Sawtooth ×2, Spring, Damper, Inertia, Friction)
- **Effect handshake over the control pipe** — *Create New Effect* / *Block Load* / *Pool* feature reports and output reports over EP0, as Windows expects
- **Device Control fixed** — selectors are list positions, not bit masks (*Stop All Effects* no longer disables the device); pause / continue / reset work
- **Block Free, per-effect gain**, one condition block per axis, PID State read-back
- **Config reply no longer truncated** — CDC transmit buffer raised to 1024 bytes, so the app reads back the saved settings correctly
- **Safer settings** — flash write is verified after saving; stored steering calibration is validated on load (a bad min/center/max falls back to defaults)
- **USB descriptor fixes** — configuration `wTotalLength` 116→107, HID class descriptor offset 91→84, `bcdDevice` now follows the firmware version
- **Build without CubeIDE** — `build.ps1` + VS Code tasks (see [Building from Source](#building-from-source))
- **Tooling** — retrying DFU flasher, HID/DirectInput probes, hardware-free simulator (`tools/`)
- **Firmware v4.0** — config struct unchanged from v3.0, so settings saved by a v3.0 build are kept

<details><summary>What was new in V3</summary>

## V3

- **STM FFB Utility** — standalone Windows desktop app (replaces web app)
- **Encoder support** — quadrature encoder on PB4/PB5 (TIM3), any PPR
- **Active bumpstop** — return force at rotation limits
- **Always-on center spring** — independent of game FFB
- **Output torque smoothing** — reduces motor noise
- **5-point custom pedal curves** — interactive curve editor with presets
- **Configurable ADC filter** — 4 levels (off/light/medium/heavy)
- **FFB profiles** — save, load, export, import named profiles
- **Firmware v3.0** with config struct v3.0

</details>

---

## Features

**Firmware**
- Full USB PID force feedback (DirectInput) — Constant Force, Ramp, Sine, Square, Triangle, Sawtooth Up/Down, Spring, Damper, Inertia, Friction
- Up to 8 simultaneous FFB effects with validated mixing
- Steering + Throttle + Brake + Clutch axes (12-bit ADC, two-stage EMA + hysteresis filter)
- H-pattern shifter (6 gears + Reverse via pushdown switch on PB8)
- 8 digital buttons
- Soft lock with cosine ramp (configurable 180°–1800°)
- Active bumpstop force at rotation limits
- Always-on center spring (independent of game FFB)
- Output torque smoothing
- Quadrature encoder support (TIM3, PB4/PB5, configurable PPR)
- Three independent failsafes: IWDG watchdog (4s), USB timeout (200ms), stuck motor detection
- All settings saved to flash — survives power cycles
- Firmware v4.0

**STM FFB Utility App**
- Standalone Windows desktop app (no browser needed)
- Live dashboard with rotating steering wheel image, pedal bars, telemetry chart
- Wheel Setup — rotation range, pulley ratio, pot sweep, encoder PPR, calibration
- FFB Tuning — all effect gains, bumpstop, center spring, torque smoothing, filter
- Pedals — per-pedal calibration, 5-point interactive curve editor, 6 presets
- Shifter — gate calibration with live position visualizer
- Profiles — save/load/export/import named profiles, 5 built-in presets
- Diagnostic — serial log, live telemetry chart, failsafe status and clear
- Auto-detects firmware version on connect

---

## Hardware

### What You Need

| Part | Notes |
|---|---|
| STM32F411 Black Pill | WeAct or clone, 25 MHz HSE crystal required |
| BTS7960 motor driver | 43A H-bridge module |
| 775 DC motor | 12V, geared down via belt/pulley |
| B10K potentiometer | For steering (and pedals/shifter if used) |
| Quadrature encoder | Optional — any PPR, connects to PB4/PB5 |
| 12V PSU | ATX PSU works well |
| USB cable | Data cable, not charge-only |

### Pin Mapping

| Pin | Function |
|---|---|
| PA0 | Steering pot (ADC) |
| PA1 | Throttle pot (ADC) |
| PA2 | Brake pot (ADC) |
| PA3 | Clutch pot (ADC) |
| PA4 | Shifter X pot (ADC) |
| PA5 | Shifter Y pot (ADC) |
| PA8 | BTS7960 RPWM (TIM1 CH1) |
| PA9 | BTS7960 LPWM (TIM1 CH2) |
| PA11 | USB D− *(reserved)* |
| PA12 | USB D+ *(reserved)* |
| PB0–PB7 | Buttons 1–8 (active LOW, internal pull-up) |
| PB8 | Reverse gear switch (active LOW, internal pull-up) |
| PB4 | Encoder A — TIM3 CH1 *(encoder mode only)* |
| PB5 | Encoder B — TIM3 CH2 *(encoder mode only)* |
| PC13 | Onboard LED (heartbeat blink = firmware running) |

### BTS7960 Wiring

| BTS7960 Pin | Connect To |
|---|---|
| M+ | Motor terminal 1 |
| M− | Motor terminal 2 |
| B+ | 12V (PSU yellow, 15A fuse recommended) |
| B− | GND (common) |
| RPWM | PA8 |
| LPWM | PA9 |
| R_EN | 3.3V (tie HIGH permanently) |
| L_EN | 3.3V (tie HIGH permanently) |
| VCC | 5V |
| GND | GND (common) |

### Potentiometer Wiring

```
Left pin   → 3.3V
Middle pin → ADC pin (PA0–PA5)
Right pin  → GND
```

> **Tip:** Add a 100nF ceramic capacitor from each pot wiper to GND to reduce ADC noise.

### Encoder Wiring (optional)

```
Encoder A → PB4
Encoder B → PB5
VCC       → 3.3V or 5V (check encoder spec)
GND       → GND
```

Switch between pot and encoder in the app: Wheel Setup → Input Source.

---

## Flashing

1. Plug STM32 to PC via USB
2. Hold **BOOT0**, press and release **RESET**, then release **BOOT0** — board enters DFU mode
3. Open **STM32CubeProgrammer** → select **USB** → click Refresh → `USB1` appears
4. Open File → select `FFBWheel.elf` from [Releases](../../releases/latest)
   (or `Firmware/FFBWheel_v4.0.bin` / a `.bin` you built yourself — then set *Start address* to `0x08000000`)
5. Click Download → wait → Disconnect → press RESET

**DFU keeps failing?** Some Black Pill clones have an unreliable USB bootloader (random "Write failed", corrupted flash that
still reports success). `tools/flash_chunks.ps1` writes in small verified pieces, re-writes any sector that does not read
back correctly, and only finishes when the whole image matches:

```
powershell -ExecutionPolicy Bypass -File tools\flash_chunks.ps1 -Bin Firmware\FFBWheel_v4.0.bin
```

An ST-Link over SWD avoids the USB bootloader entirely.

After flashing the LED blinks and the device appears as **FFB Steering Wheel** in Device Manager and joy.cpl.

---

## STM FFB Utility App

Download `STM FFB Utility Setup.exe` from [Releases](../../releases/latest) and install it.

### First-Time Calibration

1. **Wheel Setup** — set Rotation Range, Pulley Ratio, Pot Sweep (or switch to Encoder and set PPR)
2. **Wheel Setup** — turn full left → *Set Left Lock*, center → *Set Center*, full right → *Set Right Lock*
3. **Pedals** — for each pedal: release → *Set Released*, full press → *Set Full Press*
4. **Shifter** — move to each gate position → click matching button
5. **FFB Tuning** — start with Spring 65%, Strength 80%
6. Click **Save to Flash**

---

## Serial Commands

The firmware uses a JSON protocol over CDC (115200 baud). The app handles this automatically, but you can also use any serial terminal.

### Commands

| Command | Description |
|---|---|
| `GET_CONFIG` | Returns full config JSON |
| `GET_LIVE` | Returns live sensor values |
| `GET_STATUS` | Returns failsafe state, uptime |
| `SAVE` | Write config to flash |
| `RESET` | Load factory defaults |
| `CLEAR_FAILSAFE` | Clear triggered failsafe |
| `CALIBRATE_CENTER` | Save current steering position as center |
| `CALIBRATE_MIN` | Save current steering position as left lock |
| `CALIBRATE_MAX` | Save current steering position as right lock |
| `CAL_THR_MIN/MAX` | Throttle calibration |
| `CAL_BRAKE_MIN/MAX` | Brake calibration |
| `CAL_CLUTCH_MIN/MAX` | Clutch calibration |
| `CAL_SHFT_LEFT/RIGHT/FWD/REV` | Shifter gate calibration |

### SET Parameters

`SET <key> <value>`

| Key | Description |
|---|---|
| `range` | Rotation range 180–1800° |
| `ratio` | Pulley ratio |
| `pot_deg` | Pot sweep degrees |
| `invert` | Invert steering 0/1 |
| `input_mode` | 0=pot, 1=encoder |
| `encoder_ppr` | Encoder pulses per revolution |
| `strength` | Global FFB strength 0–100 |
| `spring` / `damper` / `friction` / `inertia` | Effect gains 0–100 |
| `max_torque` | Safety torque ceiling 0–100 |
| `filter` | ADC filter 0=off 1=light 2=medium 3=heavy |
| `bumpstop` | Bumpstop strength 0–100 |
| `center_spring` | Always-on center spring 0–100 |
| `torque_smooth` | Output smoothing 0–100 |
| `deadzone` | Center deadzone degrees |
| `thr_curve` / `brake_curve` / `clutch_curve` | 0=custom 1=linear 2=square 3=cubic |
| `thr_pts` / `brake_pts` / `clutch_pts` | Custom curve: `0,25,50,75,100` |

---

## Failsafe System

| Failsafe | Trigger | Action |
|---|---|---|
| IWDG Watchdog | Firmware freeze >4s | MCU reset, motor stops |
| USB Timeout | No FFB data >200ms | Motor stops |
| Stuck Motor | >80% torque, <2° movement, >2s | Motor stops |

---

## Troubleshooting

**Wheel not appearing in Windows** — Use a data USB cable. Press RESET after flashing.

**FFB not working** — Check joy.cpl axes first. Enable FFB in game settings.

**Windows / EmuWheel says the wheel is not FFB capable** — Run `tools/di_probe.ps1` (what DirectInput sees: it should list the wheel with
`force feedback: YES` and its effect types) and `tools/hid_probe.ps1` (descriptor parse + effect create / block load / free handshake;
add `-Move` to run the motor briefly). After flashing a different firmware revision, remove the old wheel in Device Manager
(*View → Show hidden devices*, uninstall the HID game controller and USB composite entries) and replug so Windows re-reads the descriptor.

**Steering inverted** — Use Invert toggle in app, or swap M+/M− on BTS7960.

**Motor runs at startup** — Redo center calibration.

**Values fluctuating** — Normal for unconnected pins. Add 100nF caps to reduce noise.

---

## Safety

- Start with **Max Torque at 50%** until everything is verified
- Add a **physical E-STOP** between PSU PS_ON and GND
- Always test at low strength with the wheel in hand first
- **Heatsink the BTS7960** for sessions longer than 30 minutes
- Use a **15A fuse** on the 12V motor supply

---

## Building from Source

**Without CubeIDE (VS Code / any terminal)** — needs only the Arm GNU Toolchain (`winget install -e --id Arm.GnuArmEmbeddedToolchain`):

```
powershell -ExecutionPolicy Bypass -File build.ps1            # Release (-Os)  ->  build/Release/FFBWheel.{elf,bin,hex}
powershell -ExecutionPolicy Bypass -File build.ps1 -Config Debug
```

In VS Code press **Ctrl+Shift+B** (tasks in `.vscode/tasks.json`). Details in [BUILDING.md](BUILDING.md).

**STM32CubeIDE** — open the project (pre-configured for STM32F411CEU6), `Project → Build All`, flash `Debug/FFBWheel.elf` (or `Release/`) with STM32CubeProgrammer.

**HID descriptor** — `Core/Src/usb_hid_desc.c` and `Core/Inc/usb_hid_desc_size.h` are generated. Edit `tools/gen_hid_desc.py`
and run `python tools/gen_hid_desc.py .` from the repository root; the build fails (`_Static_assert`) if descriptor, size
and report structs disagree.

---

## Testing

| What | How |
|---|---|
| FFB engine unit test (no hardware) | `tools/host_test/test_ffb_engine.c` (command in the file header) |
| Windows PID host simulation — replays the report sequence DirectInput uses for Forza EmuWheel's effects (Constant, Sine, Spring, Damper) against the real descriptor and engine | `tools/host_test/pid_host_sim.py` |
| Descriptor as Windows parses it + effect handshake (wheel plugged in) | `tools/hid_probe.ps1` |
| Is the wheel force-feedback capable for DirectInput? (wheel plugged in) | `tools/di_probe.ps1` |

### Forza Horizon (EmuWheel + vJoy)

[Forza EmuWheel](https://github.com/EmuWheel-RE/Feeder) forwards the game's force feedback from a vJoy device to a DirectInput wheel.
It needs the wheel to be force-feedback capable with at least Constant Force, Sine, Spring and Damper effects on one actuator axis
(X = steering here). Check with `tools/di_probe.ps1` before starting EmuWheel.

---

## License

MIT License — see [LICENSE](LICENSE)

---

## Contributing

Issues and PRs welcome. Share a photo if you build one!
