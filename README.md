# Emulator

A multi-platform retro emulator built around a single `emu::ISystem` interface, so new
platforms can be added without touching the frontend. See [PLAN.md](PLAN.md) for the
architecture and roadmap.

**Status:** Phase 4 done. Systems: **NES** (passes blargg's CPU, PPU, APU and MMC3 test ROMs;
its 6502 core passes Tom Harte's SingleStepTests), **Sega Master System**, **Game Gear** and
**SG-1000** (the Z80 core passes ZEXDOC, ZEXALL and the Z80 SingleStepTests), **CHIP-8**
(passes Timendus' test suite) and a development *test card*. The frontend has rewind,
fast-forward, frame advance, screenshots, remappable controls and hotkeys, a ROM library and a
debugger (disassembly, breakpoints, watchpoints, registers, memory editor, tile / nametable /
sprite / palette viewers). Next: Atari 2600 (Phase 5).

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
`-DEMU_SST_65X02_DIR=<folder>` at an existing checkout of the 65x02 repository. The same goes
for the Z80 SingleStepTests (about 1.4 GB): `-DEMU_FETCH_Z80_TESTS=ON` or
`-DEMU_SST_Z80_DIR=<folder>`.

The instruction exercisers (ZEXDOC / ZEXALL and the Master System port of ZEXALL) take
minutes even in a release build, so they only run in release builds, or in a debug build with
`EMU_RUN_SLOW_TESTS=1` (CP/M versions) or the `[zexall-sms]` tag.

> Tip: the repository lives in OneDrive; consider excluding `build/` from syncing, it
> contains thousands of files.

## Running

```sh
emulator                         # then File > Open ROM (Ctrl+O) or drag & drop a file
emulator path/to/game.rom        # system detected from header / extension
emulator --system testcard       # systems that can boot without a ROM
```

Controller (defaults; the buttons each system has are listed in *Settings > Controls and
hotkeys*):

| Key        | Button                          |
|------------|---------------------------------|
| Arrows     | D-pad                           |
| X / Z      | A / B                           |
| S / A      | X / Y                           |
| Q / W      | L / R                           |
| Enter / RShift | Start / Select              |

Hotkeys (defaults):

| Key              | Action                                         |
|------------------|------------------------------------------------|
| Ctrl+O / Ctrl+L  | Open ROM / ROM library                         |
| Esc              | Pause / resume                                 |
| `\` / Shift+`\` | Frame advance / frame back (while paused)      |
| Backspace (hold) | Rewind                                         |
| Tab (hold) / Shift+Tab | Fast-forward / toggle fast-forward       |
| F3 / Shift+F3    | Reset / power cycle                            |
| F5 / F7          | Save / load state                              |
| F6 / Shift+F6    | Next / previous state slot                     |
| F12              | Screenshot                                     |
| F11              | Fullscreen                                     |
| Ctrl+D           | Debugger                                       |

Everything can be rebound in *Settings > Controls and hotkeys*: click a binding and press a
key or gamepad button (or move a stick), Esc cancels, right-click clears. Controller bindings
are stored per system. Gamepads are hot-pluggable (port 1 = keyboard + first pad).

- **Rewind** keeps a delta-compressed history of save states (one per frame, the newest
  whole, older ones as the XOR difference to the next). A simple NES game costs about 200
  bytes per frame, so the default 32 MB hold roughly 45 minutes; busier games need more.
  *Emulation > Rewind* sets the memory budget.
- **Fast-forward** runs at 2x, 3x, 4x, 8x or as fast as possible (*Emulation >
  Fast-forward*), without sound.
- **Frame advance / frame back** step one frame forwards or backwards (from the rewind
  history) while paused.
- **Screenshots** (F12) are saved as PNG in `screenshots/` in the user data folder
  (*File > Open screenshots folder*).
- **ROM library** (*File > ROM library*): add folders; they are scanned recursively for files
  any system recognises. Filter, sort, double-click to play. *File > Open recent* lists the
  last ten games.

Settings (bindings, hotkeys, window and view options, library folders, recent files, system
options such as the CHIP-8 compatibility profile) are saved in `settings.ini`. It, the save
files, save states and screenshots are stored in the user data folder
(`%APPDATA%\Licenta\Emulator` on Windows), shown in *Help > About*.

### Debugger

*Debug > Debugger* (Ctrl+D), *Debug > Memory* and *Debug > Viewers*, for every system that
implements `emu::IDebugger` (NES, Master System / Game Gear / SG-1000 and CHIP-8):

- **Disassembly** around the program counter. Click the gutter (or F9) to toggle a
  breakpoint; right-click for *Run to here* / *Set PC*. Continue (F5), Step into (F11), Step
  over (F10, runs a subroutine call to its return), Run one frame.
- **Breakpoints**: execution breakpoints and read / write watchpoints on an address or a
  range (e.g. `0200-02FF`). Execution stops *before* the instruction; on a watchpoint, after
  the instruction that made the access, and the message names it.
- **Registers**, editable; flags as toggle buttons. The NES also shows the PPU registers,
  the scanline and the dot; the Master System the Z80's shadow registers, I, R, IM and the
  interrupt flip-flops, the VDP registers (editable), status, line counter and the mapper.
- **Memory**: hex editor for every memory of the system (NES: CPU bus, internal RAM, PPU bus,
  nametables, OAM, palette, PRG / CHR ROM, cartridge RAM; Master System: CPU bus, RAM, VRAM,
  CRAM, ROM, cartridge RAM). Click a byte and type hex digits; bytes that just changed are
  highlighted.
- **Viewers**: NES pattern tables (in any palette), the four nametables with the visible
  screen outlined, sprites (OAM) and the palette; Master System tiles (512, in either
  palette), the name table with the visible screen outlined, sprites and the palette; in the
  TMS9918 modes (SG-1000) the background and sprite patterns, the background, the 32 sprites
  and the fixed palette.
  Hovering shows the tile, address and colour.

Inspecting never changes the machine's state, and a session interrupted by breakpoints
produces the same frames and sound as one without them (both are tested).

## NES

NTSC NES with two controllers (port 1 = keyboard + first gamepad, port 2 = second gamepad),
using the standard bindings above (X / Z = A / B, Enter / RShift = Start / Select).
Supported cartridge boards: NROM (mapper 0), MMC1 (1), UxROM (2), CNROM (3), MMC3 (4) and
AxROM (7), in iNES or NES 2.0 files. Battery-backed cartridge RAM is saved as a `.sav` file.

## Master System / Game Gear / SG-1000

NTSC Sega Master System (`.sms`) and Game Gear (`.gg`), started without a BIOS. Two
controllers on the Master System, buttons 1 / 2 on Z / X, Pause on Enter and the console's
Reset button on Right Shift; the Game Gear has one controller and Start on Enter.
*Emulation > Region* selects an export or a Japanese console (a few games change language or
refuse to run on the wrong one). Supported: the Sega mapper with up to 32 KB of cartridge RAM
(saved as a `.sav` file once a game writes to it), the Codemasters mapper (detected from its
header), all VDP modes (mode 4 with 192 / 224 / 240 lines, and the TMS9918 modes used by SG-1000
style games), line interrupts, sprite overflow / collision, the Game Gear's 12-bit palette and
stereo sound. Text written to the SDSC debug console (port `$FD`) is captured for tests.

The SG-1000 (`.sg`), the Master System's predecessor, runs on the same code with a TMS9918A
video chip (Graphic I / II, Text and Multicolor modes, its own 15-colour palette), 1 KB of RAM
and mapper-less cartridges of up to 48 KB; cartridges of up to 32 KB also get the 8 KB of RAM at
`$8000` that a few games (The Castle, Othello) carry. Same controls as the Master System, with
Pause (the console's HOLD button) on Enter; no Reset button and no region setting.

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
*Emulation > Speed* sets the instructions per frame. Both choices are remembered.

## Headless runner

```sh
emu-headless --list
emu-headless --system testcard --frames 120 --hold A --ppm out.ppm
emu-headless game.ch8 --option profile=1 --hold "Key 5" --frames 600
emu-headless tests/roms/nes/conformance.nes --hold Right --frames 120 --png out.png
emu-headless tests/roms/sms/conformance.sms --hold Right --hold 1 --frames 120 --png out.png
emu-headless tests/roms/sg/conformance.sg --frames 120 --dump-views views/
emu-headless game.nes --frames 300 --dump-views views/   # pattern tables, nametables, ...
```

Prints hashes of the final frame and of all audio produced, used for regression tests.
`--ppm` / `--png` write the final frame; `--dump-views <prefix>` writes every debugger view
as `<prefix><view>.png`.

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
