# Multi-platform emulator — implementation plan

## Goal

A desktop application that can run software for several retro platforms (CHIP-8, NES,
Sega Master System / Game Gear, Atari 2600, optionally Game Boy) behind a single
frontend, designed so that adding a new platform requires **no frontend changes**.

Key observation: platforms share CPUs. Writing a CPU core once lets several systems reuse it.

| CPU                    | Platforms                                                        |
|------------------------|------------------------------------------------------------------|
| MOS 6502 family        | NES (Ricoh 2A03), Atari 2600 (6507), Atari 7800, C64, Apple II   |
| Zilog Z80              | Sega Master System, Game Gear, ZX Spectrum, MSX, ColecoVision   |
| Sharp SM83 (Z80-like)  | Game Boy / Game Boy Color                                        |

## Components of an emulated system

- **CPU** – fetch / decode / execute, counts cycles.
- **Bus / memory map** – routes addresses to RAM, ROM, cartridge hardware or chip registers.
- **Video chip** (NES PPU, Atari TIA, SMS VDP) – produces the framebuffer.
- **Audio chip** (NES APU, SN76489, TIA audio) – produces samples.
- **Cartridge / mapper** – bank switching.
- **Input** – controller registers.
- **Timing / scheduler** – keeps every component in lockstep with a master clock.

The **frontend** (window, rendering, audio output, input mapping, ROM loading, settings,
save states, UI) never knows which system it is running.

## Tech stack

- C++20, CMake (+ Ninja), dependencies via `FetchContent`
- SDL3 (window, renderer, audio, gamepad), Dear ImGui (menus, debugger panels)
- Catch2 (tests)

## Architecture

```
┌──────────────────────────────────────────────────────────┐
│ Frontend (SDL3 + ImGui)                                  │
│  window/renderer · audio out · input mapping · ROM open   │
│  settings · save states · rewind · debugger UI           │
└───────────────▲──────────────────────────────────────────┘
                │  only talks to the ISystem interface
┌───────────────┴──────────────────────────────────────────┐
│ Core API  (ISystem, SystemInfo, SystemRegistry,          │
│            InputState, FrameView, StateWriter/Reader)    │
└───────────────▲──────────────────────────────────────────┘
                │ implemented by
┌───────────────┴──────────────────────────────────────────┐
│ Systems:  testcard/  chip8/  nes/  sms/  atari2600/  gb/  │
└───────────────▲──────────────────────────────────────────┘
                │ built from
┌───────────────┴──────────────────────────────────────────┐
│ Shared components: cpu/6502  cpu/z80  cpu/sm83           │
│   sound/sn76489 · video/tms9918 · util                   │
└──────────────────────────────────────────────────────────┘
```

- **`emu::ISystem`** (`core/include/emu/ISystem.h`) is the only contract between the frontend
  and a platform: load ROM, reset, run one frame, set input, read framebuffer, drain audio,
  save/load state, battery RAM.
- **Registration**: each system exposes `registerSystem(SystemRegistry&)`; CMake's
  `emu_add_system()` collects them and generates the registration list, so adding a system is
  one line in `systems/CMakeLists.txt`. (Dynamic plugins via a C ABI — like libretro — can be
  layered on later.)
- **CPU cores** are templates over a `Bus` type (`read`, `write`, `tick`), so the same 6502
  core serves NES and Atari 2600 with different buses/variants.
- **Timing**: per-system master clock; `runFrame()` runs until vblank. The frontend paces
  frames by wall clock and nudges the audio resampling ratio to keep the audio queue at a
  target latency (dynamic rate control).

## Repository layout

```
core/            ISystem, registry, input, state serialisation, audio buffer, hashing
components/      reusable CPU / sound / video chips (from Phase 2 on)
systems/         one folder per platform (testcard is a dev-only pipeline check)
frontend/        SDL3 + ImGui application
tools/headless/  CLI runner: run N frames, print frame/audio hash, dump screenshot
tests/           unit tests + generic per-system conformance tests (+ CPU suites, test ROMs)
```

## Phases

### Phase 0 — Foundations  ✅ done
- [x] CMake project, presets, FetchContent for SDL3 / ImGui / Catch2
- [x] Core API: `ISystem`, `SystemInfo`, `SystemRegistry`, input abstraction, state serialiser
- [x] Dev-only `testcard` system to exercise the whole pipeline
- [x] Frontend skeleton: window, ImGui menu, open ROM / drag & drop, video scaling,
      audio with dynamic rate control, keyboard + gamepad input, pause/reset,
      save-state slots, battery saves
- [x] Headless runner (frame hash / PPM dump)
- [x] Unit tests + generic system conformance tests (determinism, save-state round-trip)
- [x] GitHub Actions CI (Windows + Linux)

### Phase 1 — CHIP-8  ✅ done
Tiny virtual machine; validates the core interface end to end (ROM load, frame loop, video,
beeper, 16-key keypad input, save states). Fix interface flaws now while they are cheap.
- [x] Interpreter (`systems/chip8/Machine`) with all 35 opcodes, FX0A press-and-release
- [x] Quirks: COSMAC VIP and Modern (CHIP-48 / SUPER-CHIP) profiles, selectable speed
- [x] Passes Timendus' test suite (logo, IBM, corax+, flags, quirks) in both profiles;
      verified by eye, then recorded as frame-hash regression tests
- [x] Interface changes found along the way: generic `SystemOption`s (frontend menu,
      `--option` in emu-headless), `LoadOptions::entropySeed` for reproducible randomness
- [x] Conformance tests now also run systems that need a ROM (`tests/roms/<id>/conformance.*`)
- [ ] Later: SUPER-CHIP / XO-CHIP extensions (128x64, scrolling), remembering options per game

### Phase 2 — 6502 + NES  ✅ done
- [x] 6502 core (`components/cpu/6502`): header-only template over a `Bus`, cycle-by-cycle bus
      accesses (dummy reads/writes), NMOS and Ricoh 2A03 variants, undocumented opcodes,
      interrupt edge cases (NMI hijacking BRK/IRQ, CLI/SEI latency, branch delay), disassembler.
      Passes Tom Harte's SingleStepTests (all 256 NMOS opcodes + 2A03 variants), Klaus
      Dormann's functional test and `nestest.nes` against its reference log
- [x] iNES / NES 2.0 loader, mapper interface; NROM (0), MMC1 (1), UxROM (2), CNROM (3),
      MMC3 (4), AxROM (7); CHR RAM; battery-backed PRG RAM as `.sav`
- [x] PPU: dot-based renderer, sprites, sprite-0 hit, "loopy" scrolling, odd-frame skip,
      open bus, OAM DMA
- [x] APU: pulse, triangle, noise, DMC (with DMA stalls), frame counter, IRQs
- [x] blargg test ROMs all pass: CPU (instr_test-v5, instr_misc, instr_timing, cpu_interrupts_v2,
      dummy reads / writes, exec space), PPU (ppu_vbl_nmi, ppu_open_bus, ppu_read_buffer,
      oam_read, oam_stress), APU (apu_test, apu_reset), MMC3 (mmc3_test_2)
- [x] Timing model: the PPU runs 3 dots per CPU cycle around each memory access; the CPU sees
      the PPU's NMI and the mapper's IRQ one dot late and the APU IRQ one cycle late (each
      found by a blargg timing test)
- [x] Hand-assembled conformance ROM (`tests/roms/nes`, with a checking build script)
- [ ] Later: PAL timing, more mappers, sprite-hit / sprite-overflow test ROMs, wider game
      testing in the frontend

### Phase 3 — Frontend features  ✅ done
- [x] Rewind: `emu::RewindBuffer` (core) stores one save state per frame, the newest whole and
      older ones XOR-delta + zero-run encoded against the next newer one, dropping the oldest
      to stay within a byte budget (~200 bytes per NES frame); hold-to-rewind, frame back
- [x] Fast-forward (hold / toggle; 2x–8x or unlimited, time-budgeted), pause, frame advance
- [x] Screenshots as PNG: self-contained encoder in core (`emu::encodePng`: LZ77 + fixed
      Huffman deflate, CRC32 / Adler-32), also `--png` in emu-headless
- [x] Settings file (`settings.ini`): window / view options, per-system options, recent ROMs
- [x] Remapping UI for controller bindings (keyboard, gamepad buttons and axes, stored per
      system) and for all hotkeys, with capture, conflict warnings and reset to defaults
- [x] ROM library: background recursive scan of chosen folders, filter, sortable table
- [x] Debugger interface in core (`emu::IDebugger`, optional per system via
      `ISystem::debugger()`), and `emu::DebugControl`, shared by all systems: execution
      breakpoints, read / write watchpoints on ranges, run-to (step over), stopping mid-frame
      and resuming exactly where it stopped
- [x] NES debugger: CPU + PPU registers, 9 memory regions, 6502 disassembly, pattern table /
      nametable / sprite / palette viewers (also `--dump-views` in emu-headless); CHIP-8
      debugger: registers, stack, memory, display
- [x] Debugger UI: disassembly with breakpoint gutter, step into / over, run to here, set PC,
      editable registers and flags, breakpoint list, hex memory editor, viewers with tooltips
- [x] Tests: rewind buffer round trips, PNG (decoded by an independent inflater), and for every
      system with a debugger: inspection has no side effects, breakpoints stop before the
      instruction, and runs interrupted by breakpoints / watchpoints stay bit-identical
- [ ] Later: step out, conditional breakpoints, breakpoints saved per game, symbol files
      (cc65 `.dbg` / `.lbl`), trace logger, rewind thumbnails, shaders, per-game settings

### Phase 4 — Z80 + Sega Master System / Game Gear / SG-1000  ✅ done
- [x] Z80 core (`components/cpu/z80`): header-only template over a `Bus`, T-state accurate
      memory / I/O / opcode-fetch timing, all documented and undocumented opcodes (DD/FD/CB/ED,
      DDCB/FDCB), undocumented flags X/Y including MEMPTR (WZ) and Q (SCF/CCF), block-instruction
      repeat flags, IM 0/1/2, NMI, HALT, EI delay, LD A,I/R parity quirk, R register,
      disassembler. Passes ZEXDOC, ZEXALL and all 1,604 files of the Z80 SingleStepTests
      (registers, T-states, memory and per-T-state bus accesses)
- [x] SN76489 PSG (`components/sound/sn76489`): 3 tones + noise (16-bit LFSR), box-filter
      resampling to 48 kHz, DC-blocking filter, Game Gear stereo; unit tests
- [x] VDP: mode 4 (192 / 224 / 240 lines, scroll locks, left column blank, 8x16 and zoomed
      sprites, 8-per-line limit, overflow / collision), TMS9918 modes (Graphic I/II, Text,
      Multicolor) with their sprites, line counter interrupts, V / H counters, CRAM latch,
      read buffer; Game Gear 12-bit palette and 160x144 window
- [x] System: Sega and Codemasters mappers, cartridge RAM (`.sav`), port decoding (A7/A6/A0),
      I/O control (TH lines, H counter latch, region detection), Pause NMI, Reset button,
      Game Gear ports and Start, SDSC debug console capture; registered as `sms` and `gg`
      (header-based detection), save states, region option
- [x] SG-1000 as a third model (`sg`, `.sg`): the VDP as a TMS9918A (8 registers, command
      port semantics, no mode 4 / line interrupts / CRAM, its own palette), 1 KB of RAM,
      mapper-less 48 KB cartridges with 8 KB of RAM at $8000 in small ones, Pause on the NMI
- [x] Debugger: Z80 + VDP + mapper registers, memory regions per model, Z80 disassembly, tile /
      name table / sprite / palette viewers, in mode 4 and in the TMS9918 modes
- [x] Hand-assembled conformance ROMs (`tests/roms/sms`, the same program with a Game Gear
      header in `tests/roms/gg`, and a TMS9918 one in `tests/roms/sg`); their listings are
      checked against the Z80 disassembler
- [x] Tests: SMS / SG-specific (interrupt per frame, input, Pause NMI, mappers, memory maps,
      TMS9918 palette, copier header) and the Master System port of ZEXALL, which reports
      through the SDSC console
- [ ] Later: PAL timing, BIOS boot, Korean / 4 PAK / other mappers, SMS1 VDP quirks
      (name table mask, sprite zoom), light phaser / paddle, FM sound unit (YM2413), Game Gear
      link port, VDP test ROMs (FluBBa's SmsVdpTest) and wider game testing; SC-3000
      (keyboard, PPI) and Taiwanese SG-1000 cartridges with extra RAM / mappers; TMS9918 quirks
      (mode combinations, sprite fetch timing)

### Phase 5 — Atari 2600  ✅ done
Reuses the 6502 core (6507: 13 address lines, no interrupts). The TIA is clocked per colour
clock, three per CPU cycle, inside every bus access; WSYNC holds the CPU through RDY.
- [x] RIOT 6532 (`components/io/m6532`): 128 bytes of RAM, interval timer (1 / 8 / 64 / 1024
      prescaler, fast count after wrap, flag read / clear timing), ports A / B with DDRs, PA7
      edge detection; unit tests against the datasheet behaviour
- [x] TIA video: 228-clock lines, WSYNC / RSYNC, VSYNC / VBLANK, playfield (reflect, score,
      priority), players (NUSIZ copies, double / quad width, reflect, VDEL), missiles
      (RESMP), ball (VDEL), position counters with RESxx timing (HBLANK / visible / late
      HBLANK), HMOVE with movement clocks and the extended-HBLANK comb, delayed register
      writes, collision latches, fire buttons (with latch), paddle capacitors (dump / charge),
      NTSC and PAL palettes; unit tests for positions, copies, HMOVE, collisions, inputs
- [x] TIA audio: two channels, AUDC waveforms (poly4 / poly5 / poly9, div 2 / 6 / 31 / 93, div-3
      prescaler), 31.4 kHz channel clock, box-filter resampling to 48 kHz, DC blocker; tests
      for every waveform's period, the divider and the output pitch
- [x] Cartridges: 2K, 4K, F8 / F6 / F4 (+ Superchip RAM), F0, FA, FE, E0, 3F, E7, detected by
      size and signatures like Stella; DPC and Supercharger images are refused with a message
- [x] System (`a26`, `.a26` and `.bin` of a 2600 size): bus decoding and mirroring, open-bus
      bits on TIA reads, frames delimited by VSYNC (with a fallback for programs that never
      sync), a fixed 160x240 window, NTSC / PAL detected from the lines per frame (or forced),
      joysticks, paddles, console switches and difficulty / TV-type options, seeded power-on
      RAM, save states
- [x] Debugger: 6507 / TIA / RIOT / bank registers, memory regions (CPU bus, RIOT RAM, TIA
      registers, cartridge ROM and RAM), viewers for the objects' current set-up and position
      and for the palettes
- [x] Frontend: analogue axes in `InputLayout` (paddles follow the mouse, with a sensitivity
      setting); Left / Right also turn the paddle in the system
- [x] Flicker reduction (display option, default 4 frames): the TIA records per pixel the
      colour (palette index) and the sprites it came from, for the last 4 frames (kept in save
      states). A sprite's pixels stay lit until that sprite is drawn again within 8 pixels (no
      trails for moving objects, full colour for multiplexed ones, e.g. Pac-Man, Asteroids);
      the playfield / background is averaged in linear light
- [x] Hand-assembled conformance ROM (`tests/roms/a26`, listing checked against the 6502
      disassembler) and system tests (WSYNC timing, TV detection, bankswitching on the bus,
      switches, paddles, debugger)
- [ ] Later: DPC / DPC+ / CDF / Supercharger / other bankswitch schemes, starfield and other
      HMOVE-during-draw effects, NUSIZ changes while drawing, SECAM, keypad / driving
      controllers, golden-frame regression tests with the 6502.ts TIA test ROMs, game testing

### Phase 6 — optional: Game Boy
SM83, PPU pixel FIFO, MBC1/3/5; blargg + Mooneye test ROMs.

### Ongoing — polish
Shaders / scaling filters, config files, error handling, documentation.

## Testing strategy
- **CPU unit tests**: per-instruction JSON suites in CI.
- **Test ROMs**: headless runner executes N frames, compares framebuffer hash or a result
  byte written by the ROM.
- **Regression**: frame hashes of homebrew after scripted input.
- **Save-state round-trip** (generic, runs for every registered system): save → load → run
  must be bit-identical to an uninterrupted run.

## Checklist: adding a new platform
(Header names inside `systems/<name>/` must be unique across systems: the tests see every
system's include directory, so e.g. the 2600's cartridge header is `A26Cartridge.h`.)

1. Create `systems/<name>/` implementing `emu::ISystem` and `registerSystem()`.
2. Reuse or add components under `components/`.
3. Add `emu_add_system(<name>)` to `systems/CMakeLists.txt`.
4. Describe the controller in `SystemInfo::input` (buttons with standard-button hints); the
   frontend derives default key bindings from it.
5. Declare user-facing settings (compatibility, speed, ...) as `SystemInfo::options`.
6. If the system needs a ROM, add a small redistributable `tests/roms/<name>/conformance.*`
   so the generic conformance tests can run it; add third-party test suites (downloaded at
   configure time) with expected frame hashes in `tests/systems/<name>/`.

No frontend changes. If one is needed, the core API is missing something.

## Risks
- **Accuracy rabbit hole** – target "runs the library well", not cycle-perfect everywhere.
- **Scope** – 2–3 polished systems + a debugger beat 6 half-working ones.
- **Legal** – no commercial ROMs/BIOS in the repo; use homebrew / public-domain test ROMs;
  BIOS files are user-supplied and optional.

## References
NESdev Wiki · SMS Power! · Pan Docs (Game Boy) · Stella Programmer's Guide (Atari 2600) ·
Tom Harte's ProcessorTests / SingleStepTests.
