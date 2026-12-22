# Building without STM32CubeIDE (VS Code or any terminal)

1. Install the Arm GNU Toolchain and make sure `arm-none-eabi-gcc` is on PATH (open a **new** terminal afterwards):
   `winget install -e --id Arm.GnuArmEmbeddedToolchain`
   or download it from <https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads>.
2. Build: `powershell -ExecutionPolicy Bypass -File build.ps1` (Release, -Os, same flags as the CubeIDE Release config),
   `-Config Debug` for -O0, `-Clean` to start over. Output: `build/<Config>/FFBWheel.{elf,bin,hex,map}`.
   In VS Code: **Terminal > Run Build Task** (Ctrl+Shift+B).
3. Flash: put the board in DFU mode (BOOT0 + tap NRST) and run `tools/flash_chunks.ps1 -Bin build/Release/FFBWheel.bin`
   (needs STM32CubeProgrammer). It is a retrying, verifying flasher for boards whose USB DFU is unreliable; with a
   healthy board, plain `STM32_Programmer_CLI -c port=USB1 -w build/Release/FFBWheel.bin 0x08000000 -v` also works.

## HID descriptor
`Core/Src/usb_hid_desc.c` and `Core/Inc/usb_hid_desc_size.h` are **generated**. Edit `tools/gen_hid_desc.py`, then run
`python tools/gen_hid_desc.py .` from the repository root. A `_Static_assert` fails the build if they disagree, and the
report structs in `usb_hid_desc.h` are size-checked against the descriptor.

## Checks that need no hardware (Linux/macOS/WSL, gcc + python3)
- `tools/host_test/test_ffb_engine.c`: engine unit test (command in the file header).
- `tools/host_test/pid_host_sim.py`: replays the report sequence a Windows PID host uses for Forza EmuWheel's effects.

## Checks with the wheel plugged in (Windows)
- `tools/hid_probe.ps1`: Windows' parse of the descriptor + effect create / block load / free handshake (`-Move` runs the motor).
- `tools/di_probe.ps1`: whether DirectInput lists the wheel as force-feedback capable and which effects it exposes.
