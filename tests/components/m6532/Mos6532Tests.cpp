// MOS 6532 RIOT: RAM, interval timer and I/O ports, addressed as the Atari 2600 maps them
// (RAM at $80-$FF, ports at $280-$283, timer at $284/$285 and $294-$297).

#include "emu/State.h"
#include "emu/io/Mos6532.h"

#include <catch2/catch_test_macros.hpp>

using emu::io::Mos6532;

namespace {

constexpr std::uint16_t SWCHA = 0x280, SWACNT = 0x281, SWCHB = 0x282, SWBCNT = 0x283;
constexpr std::uint16_t INTIM = 0x284, TIMINT = 0x285;
constexpr std::uint16_t TIM1T = 0x294, TIM8T = 0x295, TIM64T = 0x296, T1024T = 0x297;

Mos6532 freshRiot()
{
    Mos6532 riot;
    riot.reset();
    return riot;
}

} // namespace

TEST_CASE("6532: RAM", "[m6532]")
{
    auto riot = freshRiot();
    riot.write(0x80, 0x12);
    riot.write(0xFF, 0x34);
    CHECK(riot.read(0x80) == 0x12);
    CHECK(riot.read(0xFF) == 0x34);
    CHECK(riot.read(0x180) == 0x12); // A8 is not decoded
    CHECK(riot.ram()[0x7F] == 0x34);
}

TEST_CASE("6532: the timer counts in its interval, then every cycle after wrapping", "[m6532]")
{
    auto riot = freshRiot();
    riot.write(TIM64T, 3);
    CHECK(riot.peek(INTIM) == 3);
    riot.tick(); // the first decrement comes immediately
    CHECK(riot.peek(INTIM) == 2);
    riot.tick(63);
    CHECK(riot.peek(INTIM) == 2);
    riot.tick();
    CHECK(riot.peek(INTIM) == 1);
    riot.tick(64);
    CHECK(riot.peek(INTIM) == 0);
    CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) == 0);
    riot.tick(63);
    CHECK(riot.peek(INTIM) == 0);
    riot.tick();
    CHECK(riot.peek(INTIM) == 0xFF);
    CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) != 0);
    riot.tick();
    CHECK(riot.peek(INTIM) == 0xFE); // now one per cycle
    riot.tick(10);
    CHECK(riot.peek(INTIM) == 0xF4);

    SECTION("reading the timer clears the flag and returns to the prescaler rate")
    {
        CHECK(riot.read(INTIM) == 0xF4);
        CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) == 0);
        riot.tick(64); // the prescaler kept running: exactly one step in any 64 cycles
        CHECK(riot.peek(INTIM) == 0xF3);
    }
    SECTION("writing restarts it")
    {
        riot.write(TIM8T, 10);
        CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) == 0);
        riot.tick();
        CHECK(riot.peek(INTIM) == 9);
        riot.tick(8);
        CHECK(riot.peek(INTIM) == 8);
    }
}

TEST_CASE("6532: timer intervals", "[m6532]")
{
    const struct {
        std::uint16_t address;
        int interval;
    } cases[] = {{TIM1T, 1}, {TIM8T, 8}, {TIM64T, 64}, {T1024T, 1024}};
    for (const auto& c : cases) {
        auto riot = freshRiot();
        riot.write(c.address, 100);
        riot.tick(1 + 10 * c.interval);
        CHECK(riot.peek(INTIM) == 89);
        CHECK(riot.interval() == c.interval);
    }
}

TEST_CASE("6532: reading the timer in the cycle it wraps keeps the flag", "[m6532]")
{
    auto riot = freshRiot();
    riot.write(TIM1T, 0);
    riot.tick(); // wraps now
    CHECK(riot.read(INTIM) == 0xFF);
    CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) != 0);
    riot.tick();
    riot.read(INTIM);
    CHECK((riot.peek(TIMINT) & Mos6532::kTimerFlag) == 0);
}

TEST_CASE("6532: ports and data direction", "[m6532]")
{
    auto riot = freshRiot();
    riot.setPortAInput(0b1010'0101);
    riot.setPortBInput(0b0000'1011);
    CHECK(riot.read(SWCHA) == 0b1010'0101); // all inputs after reset
    CHECK(riot.read(SWCHB) == 0b0000'1011);

    riot.write(SWACNT, 0xF0); // high nibble output
    riot.write(SWCHA, 0x30);
    CHECK(riot.read(SWCHA) == 0x25); // (latch | ~DDR) & pins: outside lows win
    CHECK(riot.read(SWACNT) == 0xF0);
    CHECK(riot.portAOutput() == 0x3F); // inputs float high

    riot.write(SWBCNT, 0x01);
    riot.write(SWCHB, 0x00);
    CHECK(riot.read(SWCHB) == 0b0000'1010);
}

TEST_CASE("6532: PA7 edge detection", "[m6532]")
{
    auto riot = freshRiot();
    riot.setPortAInput(0xFF);
    riot.write(0x284, 0); // edge control (A4 = 0): negative edge, no IRQ
    riot.setPortAInput(0x7F);
    CHECK((riot.peek(TIMINT) & Mos6532::kEdgeFlag) != 0);
    riot.read(TIMINT); // reading the flags clears the edge flag
    CHECK((riot.peek(TIMINT) & Mos6532::kEdgeFlag) == 0);
    riot.setPortAInput(0xFF); // positive edge: ignored
    CHECK((riot.peek(TIMINT) & Mos6532::kEdgeFlag) == 0);

    riot.write(0x287, 0); // positive edge, IRQ enabled
    riot.setPortAInput(0x7F);
    riot.setPortAInput(0xFF);
    CHECK((riot.peek(TIMINT) & Mos6532::kEdgeFlag) != 0);
    CHECK(riot.irq());
}

TEST_CASE("6532: state round trip", "[m6532]")
{
    auto a = freshRiot();
    a.write(0x90, 0x55);
    a.write(SWACNT, 0x0F);
    a.write(SWCHA, 0x0A);
    a.write(TIM8T, 77);
    a.tick(123);

    emu::StateWriter w;
    Mos6532::serialize(a, w);
    Mos6532 b;
    emu::StateReader r(w.data());
    Mos6532::serialize(b, r);

    a.tick(5000);
    b.tick(5000);
    CHECK(a.peek(INTIM) == b.peek(INTIM));
    CHECK(a.peek(TIMINT) == b.peek(TIMINT));
    CHECK(b.read(0x90) == 0x55);
    CHECK(b.read(SWCHA) == a.read(SWCHA));
}
