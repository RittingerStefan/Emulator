// Instruction-level tests for the CHIP-8 interpreter. Each test assembles a few opcodes,
// runs them and inspects the machine state.

#include "Chip8System.h"
#include "Machine.h"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <vector>

using emu::systems::chip8::Chip8System;
using emu::systems::chip8::Machine;
using emu::systems::chip8::Quirks;

namespace {

Machine boot(std::initializer_list<std::uint16_t> ops, Quirks quirks = Quirks::cosmacVip())
{
    std::vector<std::uint8_t> program;
    for (std::uint16_t op : ops) {
        program.push_back(static_cast<std::uint8_t>(op >> 8));
        program.push_back(static_cast<std::uint8_t>(op));
    }
    Machine m;
    REQUIRE(m.reset(program, 0));
    m.quirks = quirks;
    return m;
}

void steps(Machine& m, int count)
{
    for (int n = 0; n < count; ++n)
        m.step();
}

} // namespace

TEST_CASE("chip8: reset installs the font and program")
{
    Machine m = boot({0x1234});
    CHECK(m.pc == 0x200);
    CHECK(m.memory[0x200] == 0x12);
    CHECK(m.memory[0x201] == 0x34);
    CHECK(m.memory[Machine::kFontStart] == 0xF0); // top row of "0"

    std::vector<std::uint8_t> tooBig(Machine::kMaxProgramSize + 1);
    CHECK_FALSE(m.reset(tooBig, 0));
}

TEST_CASE("chip8: jumps, calls and returns")
{
    Machine m = boot({0x2206, 0x0000, 0x0000, 0x00EE});
    m.step();
    CHECK(m.pc == 0x206);
    CHECK(m.sp == 1);
    m.step();
    CHECK(m.pc == 0x202);
    CHECK(m.sp == 0);

    Machine j = boot({0x1ABC});
    j.step();
    CHECK(j.pc == 0xABC);
}

TEST_CASE("chip8: conditional skips")
{
    Machine m = boot({0x6005, 0x3005, 0x0000, 0x4005, 0x6107, 0x5010, 0x9010});
    steps(m, 2); // LD V0,5 ; SE V0,5 -> skip
    CHECK(m.pc == 0x206);
    steps(m, 1); // SNE V0,5 -> no skip
    CHECK(m.pc == 0x208);
    steps(m, 2); // LD V1,7 ; SE V0,V1 -> no skip
    CHECK(m.pc == 0x20C);
    steps(m, 1); // SNE V0,V1 -> skip
    CHECK(m.pc == 0x210);
}

TEST_CASE("chip8: 7XNN adds without touching VF")
{
    Machine m = boot({0x60FF, 0x6F07, 0x7002});
    steps(m, 3);
    CHECK(m.v[0] == 0x01);
    CHECK(m.v[0xF] == 0x07);
}

TEST_CASE("chip8: arithmetic sets VF after the result")
{
    SECTION("8XY4 carry")
    {
        Machine m = boot({0x60F0, 0x6120, 0x8014});
        steps(m, 3);
        CHECK(m.v[0] == 0x10);
        CHECK(m.v[0xF] == 1);
    }
    SECTION("8XY5 no borrow sets VF")
    {
        Machine m = boot({0x6010, 0x6110, 0x8015});
        steps(m, 3);
        CHECK(m.v[0] == 0);
        CHECK(m.v[0xF] == 1);
    }
    SECTION("8XY5 borrow clears VF")
    {
        Machine m = boot({0x6001, 0x6102, 0x8015});
        steps(m, 3);
        CHECK(m.v[0] == 0xFF);
        CHECK(m.v[0xF] == 0);
    }
    SECTION("8XY7")
    {
        Machine m = boot({0x6001, 0x6103, 0x8017});
        steps(m, 3);
        CHECK(m.v[0] == 2);
        CHECK(m.v[0xF] == 1);
    }
    SECTION("VF as the destination: the flag wins")
    {
        Machine m = boot({0x6FF0, 0x6120, 0x8F14});
        steps(m, 3);
        CHECK(m.v[0xF] == 1);
    }
}

TEST_CASE("chip8: shift quirk")
{
    SECTION("COSMAC VIP shifts VY into VX")
    {
        Machine m = boot({0x6000, 0x6103, 0x8016});
        steps(m, 3);
        CHECK(m.v[0] == 0x01);
        CHECK(m.v[0xF] == 1);
    }
    SECTION("modern shifts VX in place")
    {
        Machine m = boot({0x6081, 0x6103, 0x801E}, Quirks::modern());
        steps(m, 3);
        CHECK(m.v[0] == 0x02);
        CHECK(m.v[0xF] == 1);
    }
}

TEST_CASE("chip8: VF reset quirk on logic operations")
{
    Machine vip = boot({0x6F05, 0x8011});
    steps(vip, 2);
    CHECK(vip.v[0xF] == 0);

    Machine modern = boot({0x6F05, 0x8011}, Quirks::modern());
    steps(modern, 2);
    CHECK(modern.v[0xF] == 5);
}

TEST_CASE("chip8: jump quirk")
{
    Machine vip = boot({0x6010, 0x6220, 0xB300});
    steps(vip, 3);
    CHECK(vip.pc == 0x310); // NNN + V0

    Machine modern = boot({0x6010, 0x6320, 0xB300}, Quirks::modern());
    steps(modern, 3);
    CHECK(modern.pc == 0x320); // XNN + VX with X = 3
}

TEST_CASE("chip8: memory quirk on FX55 / FX65")
{
    Machine vip = boot({0xA300, 0x6011, 0x6122, 0xF155});
    steps(vip, 4);
    CHECK(vip.memory[0x300] == 0x11);
    CHECK(vip.memory[0x301] == 0x22);
    CHECK(vip.i == 0x302);

    Machine modern = boot({0xA300, 0x6011, 0x6122, 0xF155, 0x6000, 0xF065}, Quirks::modern());
    steps(modern, 6);
    CHECK(modern.i == 0x300);
    CHECK(modern.v[0] == 0x11);
}

TEST_CASE("chip8: BCD, font and index")
{
    Machine m = boot({0x60FE, 0xA300, 0xF033, 0x6107, 0xF129, 0x6205, 0xF21E});
    steps(m, 3);
    CHECK(m.memory[0x300] == 2);
    CHECK(m.memory[0x301] == 5);
    CHECK(m.memory[0x302] == 4);
    steps(m, 2);
    CHECK(m.i == Machine::kFontStart + 7 * 5);
    steps(m, 2);
    CHECK(m.i == Machine::kFontStart + 7 * 5 + 5);
}

TEST_CASE("chip8: drawing XORs pixels and reports collisions")
{
    // Draw the "0" glyph at (0,0) twice: the second draw erases it and sets VF.
    Machine m = boot({0x6000, 0xF029, 0xD005, 0xD005});
    steps(m, 3);
    CHECK(m.pixel(0, 0));
    CHECK(m.pixel(3, 0));
    CHECK_FALSE(m.pixel(4, 0));
    CHECK(m.v[0xF] == 0);
    m.step();
    CHECK_FALSE(m.pixel(0, 0));
    CHECK(m.v[0xF] == 1);
}

TEST_CASE("chip8: sprites clip at the edge but their start position wraps")
{
    // Glyph "0" (4 px wide, 5 rows) at x=62, y=30.
    SECTION("clipping")
    {
        Machine m = boot({0x603E, 0x611E, 0xF029, 0xA050, 0xD015});
        steps(m, 5);
        CHECK(m.pixel(62, 30));
        CHECK(m.pixel(63, 30));
        CHECK(m.pixel(62, 31));
        CHECK_FALSE(m.pixel(0, 30)); // not wrapped horizontally
        CHECK_FALSE(m.pixel(62, 0)); // not wrapped vertically
    }
    SECTION("wrapping")
    {
        Quirks q = Quirks::cosmacVip();
        q.clipping = false;
        Machine m = boot({0x603E, 0x611E, 0xA050, 0xD015}, q);
        steps(m, 4);
        CHECK(m.pixel(0, 30));
        CHECK(m.pixel(62, 0));
    }
    SECTION("start position wraps")
    {
        Machine m = boot({0x6042, 0x6122, 0xA050, 0xD015}); // (66, 34) -> (2, 2)
        steps(m, 4);
        CHECK(m.pixel(2, 2));
    }
}

TEST_CASE("chip8: key skips")
{
    Machine m = boot({0x6007, 0xE09E, 0x0000, 0xE0A1});
    m.setKeys(1u << 7);
    steps(m, 2);
    CHECK(m.pc == 0x206); // skipped: key 7 held
    m.step();
    CHECK(m.pc == 0x208); // not skipped
}

TEST_CASE("chip8: FX0A waits for a key press and release")
{
    Machine m = boot({0xF30A, 0x1202});
    m.step();
    steps(m, 5);
    CHECK(m.pc == 0x202); // still waiting

    m.setKeys(1u << 0xB);
    steps(m, 5);
    CHECK(m.pc == 0x202); // pressed, but not released yet

    m.setKeys(0);
    m.step();
    CHECK(m.v[3] == 0xB);
    m.step();
    CHECK(m.pc == 0x202); // executed the jump
}

TEST_CASE("chip8: timers count down at 60 Hz")
{
    Machine m = boot({0x6003, 0xF015, 0xF018});
    steps(m, 3);
    CHECK(m.soundActive());
    m.tickTimers();
    m.tickTimers();
    CHECK(m.delayTimer == 1);
    m.tickTimers();
    m.tickTimers();
    CHECK(m.delayTimer == 0);
    CHECK_FALSE(m.soundActive());
}

TEST_CASE("chip8: random numbers depend on the seed")
{
    std::vector<std::uint8_t> program = {0xC0, 0xFF, 0xC1, 0xFF, 0xC2, 0xFF};
    auto draw3 = [&](std::uint64_t seed) {
        Machine m;
        REQUIRE(m.reset(program, seed));
        steps(m, 3);
        return std::vector<std::uint8_t>{m.v[0], m.v[1], m.v[2]};
    };
    CHECK(draw3(1) == draw3(1));
    CHECK(draw3(1) != draw3(2));
}

TEST_CASE("chip8: display wait allows one sprite per frame")
{
    // I = 0x050; loop: V0 += 1; draw; jump loop. V0 counts the draws made in one frame.
    const std::vector<std::uint8_t> program = {0xA0, 0x50, 0x70, 0x01, 0xD0, 0x01, 0x12, 0x02};
    for (int profile : {Chip8System::CosmacVip, Chip8System::Modern}) {
        Chip8System system;
        system.setOption("profile", profile);
        system.setOption("speed", 4); // 100 instructions per frame
        REQUIRE(system.loadRom(program, {}).ok);
        system.runFrame();
        const int draws = system.machine().v[0];
        if (profile == Chip8System::CosmacVip)
            CHECK(draws == 1);
        else
            CHECK(draws > 1);
    }
}
