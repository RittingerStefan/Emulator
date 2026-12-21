// Atari 2600 system: the conformance program (tests/roms/a26/conformance.txt), small synthetic
// cartridges for timing, TV standard detection and bankswitching on the real bus, input, the
// console switches and the debugger.

#include "Atari2600System.h"

#include "emu/cpu/Mos6502Disassembler.h"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using emu::systems::atari2600::Atari2600System;
using Button = Atari2600System::Button;

namespace {

std::vector<std::uint8_t> conformanceRom()
{
    std::ifstream file(std::string(EMU_TEST_ROM_DIR) + "/a26/conformance.a26", std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// A 4 KB cartridge with `code` at $F000 and the reset vector pointing there.
std::vector<std::uint8_t> cart4k(std::initializer_list<std::uint8_t> code)
{
    std::vector<std::uint8_t> rom(4096, 0xFF);
    std::size_t i = 0;
    for (const auto b : code)
        rom[i++] = b;
    rom[0xFFC] = 0x00;
    rom[0xFFD] = 0xF0;
    return rom;
}

// Frames of 3 VSYNC lines + `lines` more: LDA #2, STA VSYNC, 3x STA WSYNC, LDA #0, STA VSYNC,
// then loops of STA WSYNC (255 per loop, then the rest), JMP to the start.
std::vector<std::uint8_t> frameCart(int lines)
{
    const int first = lines > 255 ? 255 : lines;
    const int rest = lines - first;
    std::vector<std::uint8_t> code = {0xA9, 0x02, 0x85, 0x00, 0x85, 0x02, 0x85, 0x02, 0x85, 0x02, 0xA9, 0x00, 0x85, 0x00,
                                      0xA2, static_cast<std::uint8_t>(first), // $F00E LDX #first
                                      0x85, 0x02, 0xCA, 0xD0, 0xFB};          // $F010 STA WSYNC, DEX, BNE $F010
    if (rest > 0) {
        code.insert(code.end(), {0xA2, static_cast<std::uint8_t>(rest), // $F015 LDX #rest
                                 0x85, 0x02, 0xCA, 0xD0, 0xFB});        // $F017 STA WSYNC, DEX, BNE $F017
    }
    code.insert(code.end(), {0x4C, 0x00, 0xF0});
    std::vector<std::uint8_t> rom(4096, 0xFF);
    std::copy(code.begin(), code.end(), rom.begin());
    rom[0xFFC] = 0x00;
    rom[0xFFD] = 0xF0;
    return rom;
}

void load(Atari2600System& sys, const std::vector<std::uint8_t>& rom)
{
    const auto result = sys.loadRom(rom, {});
    INFO(result.error);
    REQUIRE(result.ok);
}

emu::InputState hold(std::initializer_list<int> buttons)
{
    emu::InputState in;
    for (const int b : buttons)
        in.set(static_cast<std::size_t>(b), true);
    return in;
}

} // namespace

TEST_CASE("2600: the conformance listing matches its bytes", "[a26]")
{
    std::ifstream file(std::string(EMU_TEST_ROM_DIR) + "/a26/conformance.txt");
    REQUIRE(file);
    int checked = 0;
    std::string line;
    while (std::getline(file, line)) {
        if (line.size() < 7 || line[4] != ' ' || line[5] != ' ' || line.find_first_not_of("0123456789ABCDEF") != 4)
            continue;
        const auto address = static_cast<std::uint16_t>(std::stoul(line.substr(0, 4), nullptr, 16));
        std::istringstream tokens(line.substr(6));
        std::vector<std::uint8_t> bytes;
        std::string token, rest;
        while (tokens >> token) {
            if (token.size() == 2 && std::isxdigit(static_cast<unsigned char>(token[0])) &&
                std::isxdigit(static_cast<unsigned char>(token[1]))) {
                bytes.push_back(static_cast<std::uint8_t>(std::stoul(token, nullptr, 16)));
                continue;
            }
            std::getline(tokens, rest);
            rest = token + rest;
            break;
        }
        if (rest.empty() || rest[0] == ';') // data
            continue;
        std::string text = rest.substr(0, rest.find(';'));
        while (!text.empty() && text.back() == ' ')
            text.pop_back();
        INFO(line);
        const auto d = emu::cpu::m6502::disassemble(address, bytes);
        CHECK(d.text == text);
        CHECK(d.length == static_cast<int>(bytes.size()));
        ++checked;
    }
    CHECK(checked > 100);
}

TEST_CASE("2600: the conformance program runs, reads the joystick and makes sound", "[a26]")
{
    Atari2600System sys;
    load(sys, conformanceRom());
    CHECK(sys.cartridge().type() == emu::systems::atari2600::Cartridge::Type::K4);
    CHECK_FALSE(sys.pal());
    for (int i = 0; i < 10; ++i)
        sys.runFrame();
    CHECK(sys.tia().linesInLastFrame() >= 258);
    CHECK(sys.tia().linesInLastFrame() <= 266);

    const auto x = [&] { return sys.riot().ram()[0x01]; };
    const auto start = x();
    sys.setInput(0, hold({Button::Right}));
    for (int i = 0; i < 5; ++i)
        sys.runFrame();
    CHECK(x() == start + 5);
    sys.setInput(0, hold({Button::Left}));
    sys.runFrame();
    CHECK(x() == start + 4);

    // The player is drawn where x says: its 8 pixels sit on the missile locked to its centre.
    sys.setInput(0, hold({Button::Fire}));
    sys.runFrame();
    CHECK(sys.audio().audv(0) == 15);
    sys.setInput(0, {});
    sys.runFrame();
    CHECK(sys.audio().audv(0) == 0);

    std::vector<std::int16_t> samples(4096);
    sys.setInput(0, hold({Button::Fire}));
    sys.runFrame();
    while (sys.readAudio(samples) > 0) {}
    sys.runFrame();
    const auto n = sys.readAudio(samples);
    CHECK(n > 700);
    CHECK(n < 900);
    bool loud = false;
    for (std::size_t i = 0; i < n; ++i)
        loud = loud || samples[i] > 3000 || samples[i] < -3000;
    CHECK(loud);
}

TEST_CASE("2600: console switches and difficulty options", "[a26]")
{
    Atari2600System sys;
    load(sys, conformanceRom());
    sys.runFrame();
    sys.setInput(1, hold({Button::GameReset})); // either port's Reset button
    sys.runFrame();
    CHECK(sys.riot().ram()[0x01] == 0x40);
    CHECK(sys.riot().ram()[0x02] == 0x40);
    sys.setInput(1, {});

    CHECK(sys.tia().writeRegisters()[0x04] == 0x00); // NUSIZ0
    sys.setOption("left_difficulty", 1);
    sys.runFrame();
    CHECK(sys.tia().writeRegisters()[0x04] == 0x05);
    CHECK(sys.getOption("left_difficulty") == 1);

    CHECK(sys.riot().ram()[0x04] == 0xFF);
    sys.setOption("tv_type", 1);
    sys.runFrame();
    CHECK(sys.riot().ram()[0x04] == 0x0F);

    sys.setInput(0, hold({Button::GameSelect}));
    sys.runFrame();
    CHECK(sys.tia().writeRegisters()[0x06] == sys.riot().ram()[0x00]); // COLUP0 = frame counter
}

TEST_CASE("2600: flicker reduction is a display option", "[a26]")
{
    Atari2600System sys;
    load(sys, conformanceRom());
    CHECK(sys.getOption("flicker") == 2); // 4 frames by default
    emu::InputState right;
    right.set(Button::Right, true);
    sys.setInput(0, right);
    for (int i = 0; i < 10; ++i)
        sys.runFrame();
    // frame() and picture() share one buffer: copy before comparing.
    const auto copy = [](emu::FrameView f) {
        std::vector<emu::Pixel> v;
        for (int y = 0; y < f.height; ++y)
            v.insert(v.end(), f.row(y), f.row(y) + f.width);
        return v;
    };
    const auto shown = copy(sys.frame());
    CHECK(shown == copy(sys.tia().picture(4)));
    CHECK(shown != copy(sys.tia().picture(1))); // the sprite moves, so blending shows
    sys.setOption("flicker", 0);
    CHECK(sys.getOption("flicker") == 0);
    CHECK(copy(sys.frame()) == copy(sys.tia().picture(1)));
    sys.setOption("flicker", 3); // ignored
    CHECK(sys.getOption("flicker") == 0);
    // Not part of the machine: a state saved with one setting loads under another.
    emu::StateWriter w;
    sys.saveState(w);
    sys.setOption("flicker", 1);
    emu::StateReader r(w.data());
    sys.loadState(r);
    CHECK(sys.getOption("flicker") == 1);
}

TEST_CASE("2600: NTSC or PAL from the lines per frame", "[a26]")
{
    Atari2600System ntsc;
    load(ntsc, frameCart(259));
    CHECK_FALSE(ntsc.pal());
    CHECK(ntsc.info().video.fps > 59.0);
    ntsc.runFrame(); // ends at the program's first VSYNC, right after power-on
    ntsc.runFrame();
    CHECK(ntsc.tia().linesInLastFrame() == 262);

    Atari2600System pal;
    load(pal, frameCart(309));
    CHECK(pal.pal());
    CHECK(pal.info().video.fps < 51.0);
    CHECK(pal.tia().topLine() == emu::systems::atari2600::Tia::kTopLinePal);

    // The option overrides the detection.
    pal.setOption("tv", 1);
    CHECK_FALSE(pal.pal());
    pal.setOption("tv", 0);
    CHECK(pal.pal());
}

TEST_CASE("2600: WSYNC holds the CPU until the next line starts", "[a26]")
{
    Atari2600System sys;
    load(sys, cart4k({0xEA, 0x85, 0x02, 0xEA, 0x4C, 0x00, 0xF0})); // NOP; STA WSYNC; NOP; JMP $F000
    auto* dbg = sys.debugger();
    REQUIRE(dbg != nullptr);
    sys.reset(true);
    dbg->stepInstruction(); // NOP
    const auto line = sys.tia().frameLine();
    dbg->stepInstruction(); // STA WSYNC: the write lands on its third cycle
    CHECK(sys.tia().rdyLow());
    dbg->stepInstruction(); // NOP: waits for the line to end, then takes 2 cycles
    CHECK(sys.tia().frameLine() == line + 1);
    CHECK(sys.tia().hcounter() == 6);
    CHECK_FALSE(sys.tia().rdyLow());
}

TEST_CASE("2600: F8 bankswitching on the bus", "[a26]")
{
    // Bank 1 (where the console starts) reads $1FF8; the next instruction comes from bank 0,
    // which stores $42 in RAM and loops.
    std::vector<std::uint8_t> rom(8192, 0xFF);
    const std::uint8_t bank1[] = {0xAD, 0xF8, 0x1F};                         // $F000 LDA $1FF8
    const std::uint8_t bank0[] = {0xA9, 0x42, 0x85, 0x80, 0x4C, 0x07, 0xF0}; // $F003 LDA #$42; STA $80; JMP $F007
    std::copy(std::begin(bank1), std::end(bank1), rom.begin() + 0x1000);
    std::copy(std::begin(bank0), std::end(bank0), rom.begin() + 0x0003);
    rom[0x1FFC] = 0x00;
    rom[0x1FFD] = 0xF0;
    Atari2600System sys;
    load(sys, rom);
    REQUIRE(sys.cartridge().type() == emu::systems::atari2600::Cartridge::Type::F8);
    sys.runFrame();
    CHECK(sys.riot().ram()[0] == 0x42);
    CHECK(sys.cartridge().banks()[0] == 0);
}

TEST_CASE("2600: paddles", "[a26]")
{
    Atari2600System sys;
    load(sys, frameCart(259));
    sys.runFrame();
    CHECK((sys.peek(0x08) & 0x80) == 0); // joysticks: nothing charges INPT0

    sys.setOption("controller", 1);
    emu::InputState in;
    in.axes[0] = 32767; // fully clockwise: charges within a few lines
    in.set(Button::Fire, true);
    sys.setInput(0, in);
    sys.runFrame();
    CHECK((sys.peek(0x08) & 0x80) != 0);
    CHECK((sys.peek(0x280) & 0x80) == 0); // paddle 0's button on SWCHA D7
    CHECK((sys.peek(0x0C) & 0x80) != 0);  // and not on INPT4
    using Sys = Atari2600System;
    CHECK(sys.tia().paddleChargeTime(0) == Sys::kPaddleMinLines * 228);

    // Left / Right turn the knob from where the axis puts it, within its range.
    in = {};
    in.set(Button::Left, true);
    sys.setInput(0, in);
    sys.runFrame();
    const auto after1 = sys.tia().paddleChargeTime(0);
    CHECK(after1 > Sys::kPaddleMinLines * 228);
    for (int i = 0; i < 80; ++i)
        sys.runFrame();
    CHECK(sys.tia().paddleChargeTime(0) == Sys::kPaddleMaxLines * 228);
    in = {};
    in.set(Button::Right, true);
    sys.setInput(0, in);
    sys.runFrame();
    CHECK(sys.tia().paddleChargeTime(0) < Sys::kPaddleMaxLines * 228);
    // Player 2's paddle, untouched, sits in the middle of the range.
    const auto middle = Sys::kPaddleMinLines * 228 + (Sys::kPaddleMaxLines - Sys::kPaddleMinLines) * 228 / 2;
    CHECK(std::abs(sys.tia().paddleChargeTime(1) - middle) <= 1);
}

TEST_CASE("2600: debugger registers, memory and views", "[a26]")
{
    Atari2600System sys;
    load(sys, conformanceRom());
    sys.runFrame();
    auto* dbg = sys.debugger();
    REQUIRE(dbg != nullptr);
    const auto regs = dbg->registers();
    const auto find = [&](const std::string& name) {
        for (const auto& r : regs)
            if (r.name == name)
                return true;
        return false;
    };
    CHECK(find("PC"));
    CHECK(find("INTIM"));
    CHECK(find("P0 x"));
    CHECK(find("Line"));

    const auto& regions = dbg->memoryRegions();
    REQUIRE(regions.size() >= 4);
    CHECK(regions[0].size == 0x10000);
    CHECK(dbg->peek(0, 0xFFFC) == 0x00);
    CHECK(dbg->peek(0, 0xFFFD) == 0xF0);
    dbg->poke(0, 0x0085, 0x5A); // RIOT RAM through the bus
    CHECK(dbg->peek(1, 0x05) == 0x5A);
    CHECK(dbg->peek(0, 0x0185) == 0x5A); // mirrored at $0185
    CHECK(dbg->disassemble(0xF000).text == "SEI");

    emu::FrameBuffer out;
    for (int v = 0; v < static_cast<int>(dbg->views().size()); ++v) {
        std::vector<int> settings(dbg->views()[static_cast<std::size_t>(v)].settings.size(), 0);
        dbg->renderView(v, settings, out);
        CHECK(out.width() == dbg->views()[static_cast<std::size_t>(v)].width);
        CHECK(out.height() == dbg->views()[static_cast<std::size_t>(v)].height);
    }
    std::vector<int> none;
    CHECK(dbg->describeView(0, none, 10, 15).find("Player 0") == 0);
}
