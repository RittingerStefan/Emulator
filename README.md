# Emulator

A multi-platform retro emulator built around a single `emu::ISystem` interface, so new
platforms can be added without touching the frontend. See [PLAN.md](PLAN.md) for the
architecture and roadmap.

**Status:** Phase 2 done. Systems: **NES** (passes blargg's CPU, PPU, APU and MMC3 test ROMs;
its 6502 core passes Tom Harte's SingleStepTests), **CHIP-8** (passes Timendus' test suite)
and a development *test card*. Next: frontend features (Phase 3).

## Building

Requirements: CMake ≥ 3.24, Ninja, a C++20 compiler (MSVC 2022+, GCC 12+, Clang 15+).
SDL3, Dear ImGui and Catch2 are downloaded automatically on the first configure.

On Windows, run these from a *Developer PowerShell / x64 Native Tools prompt* (Visual Studio
ships CMake and Ninja), or simply open the folder in Visual Studio / CLion / VS Code, which
pick up `CMakePresets.json`.

```sh
cmake --preset debug          # or: release, tests (core + tests only, no SDL)
cmake --build --preset debug
ctest --preset debug
```

Binaries end up in `build/<preset>/bin/`.

The first configure also downloads third-party test ROMs (pinned versions, never committed)
into the build folder; turn this off with `-DEMU_FETCH_TEST_ROMS=OFF`. Tom Harte's 6502
SingleStepTests are about 1.2 GB, so they are opt-in: `-DEMU_FETCH_6502_TESTS=ON`, or point
`-DEMU_SST_65X02_DIR=<folder>` at an existing checkout of the 65x02 repository.

> Tip: the repository lives in OneDrive; consider excluding `build/` from syncing, it
> contains thousands of files.

## Running

```sh
emulator                         # then File > Open ROM (Ctrl+O) or drag & drop a file
emulator path/to/game.rom        # system detected from header / extension
emulator --system testcard       # systems that can boot without a ROM
```

| Key        | Action                          |
|------------|---------------------------------|
| Arrows     | D-pad                           |
| X / Z      | A / B                           |
| S / A      | X / Y                           |
| Q / W      | L / R                           |
| Enter / RShift | Start / Select              |
| Esc        | Pause                           |
| F3 / Shift+F3 | Reset / power cycle          |
| F5 / F7    | Save / load state               |
| F6 / Shift+F6 | Next / previous state slot   |
| F11        | Fullscreen                      |

Gamepads are supported and hot-pluggable (port 1 = keyboard + first pad). *Help > Controls*
shows the bindings for the running system.

Save files, save states and settings are stored in the user data folder
(`%APPDATA%\Licenta\Emulator` on Windows), shown in *Help > About*.

## NES

NTSC NES with two controllers (port 1 = keyboard + first gamepad, port 2 = second gamepad),
using the standard bindings above (X / Z = A / B, Enter / RShift = Start / Select).
Supported cartridge boards: NROM (mapper 0), MMC1 (1), UxROM (2), CNROM (3), MMC3 (4) and
AxROM (7), in iNES or NES 2.0 files. Battery-backed cartridge RAM is saved as a `.sav` file.

## CHIP-8

The 16-key hex keypad is mapped to the left-hand block of the keyboard:

```
CHIP-8 keypad      keyboard
 1 2 3 C           1 2 3 4
 4 5 6 D           Q W E R
 7 8 9 E           A S D F
 A 0 B F           Z X C V
```

On a gamepad, the d-pad sends 2/4/6/8 and the right face button sends 5. *Emulation >
Compatibility* switches between the original COSMAC VIP behaviour (default) and the
*Modern* behaviour most newer programs expect; if a game misbehaves, try the other one.
*Emulation > Speed* sets the instructions per frame. Choices last for the session.

## Headless runner

```sh
emu-headless --list
emu-headless --system testcard --frames 120 --hold A --ppm out.ppm
emu-headless game.ch8 --option profile=1 --hold "Key 5" --frames 600
emu-headless tests/roms/nes/conformance.nes --hold Right --frames 120 --ppm out.ppm
```

Prints hashes of the final frame and of all audio produced, used for regression tests.

## Layout

```
core/         emu::ISystem, SystemRegistry, input, save-state serialisation, utilities
components/   reusable CPU / sound / video chips (6502, Z80, ...)
systems/      one folder per platform; registered in systems/CMakeLists.txt
frontend/     SDL3 + Dear ImGui desktop application
tools/        emu-headless
tests/        unit tests + conformance tests run against every registered system
```

## Adding a platform

1. Create `systems/<name>/` with a class implementing `emu::ISystem` and a
   `emu::systems::<name>::registerSystem(SystemRegistry&)` function (see `systems/chip8`).
2. Add `emu_add_system(<name>)` to `systems/CMakeLists.txt`.
3. If it needs a ROM, add a small redistributable `tests/roms/<name>/conformance.*`.
4. Done — the frontend, headless runner and conformance tests pick it up automatically.

## Legal

No commercial ROMs or BIOS files are included or will be accepted into this repository.
