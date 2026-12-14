# Emulator

A multi-platform retro emulator built around a single `emu::ISystem` interface, so new
platforms can be added without touching the frontend. See [PLAN.md](PLAN.md) for the
architecture and roadmap.

**Status:** Phase 0 (foundations) done — core API, SDL3 + Dear ImGui frontend, headless
runner, tests, CI. The only system so far is a development *test card*; CHIP-8 is next.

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

## Headless runner

```sh
emu-headless --list
emu-headless --system testcard --frames 120 --hold A --ppm out.ppm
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
   `emu::systems::<name>::registerSystem(SystemRegistry&)` function (see `systems/testcard`).
2. Add `emu_add_system(<name>)` to `systems/CMakeLists.txt`.
3. Done — the frontend, headless runner and conformance tests pick it up automatically.

## Legal

No commercial ROMs or BIOS files are included or will be accepted into this repository.
