#include "emu/Rewind.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

namespace {

// A "machine state" that changes a little every frame and occasionally changes size.
std::vector<std::uint8_t> makeState(int frame)
{
    std::vector<std::uint8_t> s(4000 + static_cast<std::size_t>((frame / 17) % 5) * 3, 0x11);
    std::uint32_t x = static_cast<std::uint32_t>(frame) * 2654435761u;
    for (int i = 0; i < 12; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s[x % s.size()] = static_cast<std::uint8_t>(x >> 24);
    }
    s[0] = static_cast<std::uint8_t>(frame);
    s.back() = static_cast<std::uint8_t>(frame * 7);
    return s;
}

} // namespace

TEST_CASE("rewind buffer returns states newest first")
{
    emu::RewindBuffer buffer(64u << 20);
    for (int f = 0; f < 300; ++f)
        buffer.push(makeState(f));
    CHECK(buffer.size() == 300);
    // Deltas are much smaller than whole states.
    CHECK(buffer.memoryUsed() < 300 * 4000 / 4);

    std::vector<std::uint8_t> state;
    for (int f = 299; f >= 0; --f) {
        REQUIRE(buffer.pop(state));
        REQUIRE(state == makeState(f));
    }
    CHECK(buffer.empty());
    CHECK_FALSE(buffer.pop(state));
}

TEST_CASE("rewind buffer keeps working after popping and pushing again")
{
    emu::RewindBuffer buffer;
    for (int f = 0; f < 50; ++f)
        buffer.push(makeState(f));
    std::vector<std::uint8_t> state;
    for (int i = 0; i < 20; ++i)
        REQUIRE(buffer.pop(state));
    CHECK(state == makeState(30));
    for (int f = 1000; f < 1010; ++f)
        buffer.push(makeState(f));
    for (int f = 1009; f >= 1000; --f) {
        REQUIRE(buffer.pop(state));
        REQUIRE(state == makeState(f));
    }
    for (int f = 29; f >= 0; --f) {
        REQUIRE(buffer.pop(state));
        REQUIRE(state == makeState(f));
    }
    CHECK(buffer.empty());
}

TEST_CASE("rewind buffer drops the oldest states to stay within its budget")
{
    emu::RewindBuffer buffer(20000);
    for (int f = 0; f < 500; ++f) {
        buffer.push(makeState(f));
        REQUIRE(buffer.memoryUsed() <= 20000);
    }
    const std::size_t kept = buffer.size();
    CHECK(kept > 10);
    CHECK(kept < 500);

    std::vector<std::uint8_t> state;
    for (std::size_t i = 0; i < kept; ++i) {
        REQUIRE(buffer.pop(state));
        REQUIRE(state == makeState(499 - static_cast<int>(i)));
    }
    CHECK(buffer.empty());

    // Shrinking the budget drops history but keeps the newest state.
    for (int f = 0; f < 100; ++f)
        buffer.push(makeState(f));
    buffer.setCapacity(1);
    CHECK(buffer.size() == 1);
    REQUIRE(buffer.pop(state));
    CHECK(state == makeState(99));
}
