// Atari 2600 bankswitching: detection by size and signature, hotspots, cartridge RAM. The test
// images fill every 1 KB slice with its own number so a read shows which slice is mapped.

#include "A26Cartridge.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using emu::systems::atari2600::Cartridge;
using Type = Cartridge::Type;

namespace {

// Without `superchip`, one byte per 4 KB bank (offset $7F) differs, so that the image does not
// look like a Superchip one (whose RAM area holds identical bytes).
std::vector<std::uint8_t> sliced(std::size_t size, bool superchip = false)
{
    std::vector<std::uint8_t> rom(size);
    for (std::size_t i = 0; i < size; ++i)
        rom[i] = static_cast<std::uint8_t>(i / 1024);
    if (!superchip)
        for (std::size_t bank = 0; bank + 0x7F < size; bank += 4096)
            rom[bank + 0x7F] = 0xEE;
    return rom;
}

void put(std::vector<std::uint8_t>& rom, std::size_t at, std::initializer_list<std::uint8_t> bytes)
{
    for (const auto b : bytes)
        rom[at++] = b;
}

Cartridge loaded(const std::vector<std::uint8_t>& rom, Type expected)
{
    Cartridge cart;
    std::string error;
    REQUIRE(cart.load(rom, error));
    REQUIRE(cart.type() == expected);
    return cart;
}

// 1 KB slice mapped at a cartridge address.
int sliceAt(Cartridge& cart, std::uint16_t address) { return cart.peek(address); }

} // namespace

TEST_CASE("2600 cartridge: plain 2K and 4K", "[a26cart]")
{
    auto c2 = loaded(sliced(2048), Type::K2);
    CHECK(sliceAt(c2, 0x1000) == 0);
    CHECK(sliceAt(c2, 0x1C00) == 1); // 2 KB mirrored
    auto c4 = loaded(sliced(4096), Type::K4);
    CHECK(sliceAt(c4, 0x1C00) == 3);
    // A 4 KB image made of two identical halves is a mirrored 2 KB game.
    std::vector<std::uint8_t> twice(4096, 0x11);
    loaded(twice, Type::K2);
}

TEST_CASE("2600 cartridge: F8 / F6 / F4 hotspots, reads and writes", "[a26cart]")
{
    auto f8 = loaded(sliced(8192), Type::F8);
    CHECK(sliceAt(f8, 0x1000) == 4); // starts in the last bank
    f8.read(0x1FF8, 0);
    CHECK(sliceAt(f8, 0x1000) == 0);
    f8.write(0x1FF9, 0);
    CHECK(sliceAt(f8, 0x1000) == 4);
    CHECK(f8.read(0xFFF8, 0) == 3); // the access returns data from the newly selected bank (0)

    auto f6 = loaded(sliced(16384), Type::F6);
    f6.read(0x1FF7, 0);
    CHECK(sliceAt(f6, 0x1400) == 5);

    auto f4 = loaded(sliced(32768), Type::F4);
    f4.read(0x1FFB, 0);
    CHECK(sliceAt(f4, 0x1000) == 28);
    f4.read(0x1FF4, 0);
    CHECK(sliceAt(f4, 0x1000) == 0);
}

TEST_CASE("2600 cartridge: Superchip RAM", "[a26cart]")
{
    // Every bank starts with 256 equal bytes (the RAM area), which marks an SC cartridge.
    auto cart = loaded(sliced(8192, true), Type::F8SC);
    cart.write(0x1005, 0xAB);
    CHECK(cart.read(0x1085, 0) == 0xAB);
    // Reading the write port stores the data bus value.
    CHECK(cart.read(0x1006, 0x5C) == 0x5C);
    CHECK(cart.read(0x1086, 0) == 0x5C);
    cart.read(0x1FF8, 0);
    CHECK(cart.read(0x1085, 0) == 0xAB); // RAM is not banked
}

TEST_CASE("2600 cartridge: E0 slices", "[a26cart]")
{
    auto rom = sliced(8192);
    put(rom, 0x100, {0x8D, 0xE0, 0x1F}); // STA $1FE0 marks Parker Brothers
    auto cart = loaded(rom, Type::E0);
    CHECK(sliceAt(cart, 0x1000) == 4);
    CHECK(sliceAt(cart, 0x1C00) == 7);
    cart.read(0x1FE2, 0);
    cart.read(0x1FEB, 0);
    cart.read(0x1FF1, 0);
    CHECK(sliceAt(cart, 0x1000) == 2);
    CHECK(sliceAt(cart, 0x1400) == 3);
    CHECK(sliceAt(cart, 0x1800) == 1);
    CHECK(sliceAt(cart, 0x1C00) == 7);
}

TEST_CASE("2600 cartridge: 3F bank select by writes to $00-$3F", "[a26cart]")
{
    auto rom = sliced(8192);
    put(rom, 0x200, {0x85, 0x3F});
    put(rom, 0x300, {0x85, 0x3F});
    auto cart = loaded(rom, Type::F3F);
    CHECK(sliceAt(cart, 0x1000) == 0);
    CHECK(sliceAt(cart, 0x1800) == 6); // last 2 KB fixed
    cart.snoop(0x003F, 2, true);
    CHECK(sliceAt(cart, 0x1000) == 4);
    cart.snoop(0x003F, 1, false); // reads do not switch
    CHECK(sliceAt(cart, 0x1000) == 4);
    cart.snoop(0x0080, 1, true); // RAM writes do not switch
    CHECK(sliceAt(cart, 0x1000) == 4);
}

TEST_CASE("2600 cartridge: FE switches on stack traffic", "[a26cart]")
{
    auto rom = sliced(8192);
    put(rom, 0x10, {0x20, 0x00, 0xD0, 0xC6, 0xC5}); // JSR $D000; DEC $C5 (Decathlon)
    auto cart = loaded(rom, Type::FE);
    CHECK(sliceAt(cart, 0x1000) == 0);
    // JSR $D000: pushes to $01FF / $01FE, then fetches the high byte $D0 (bit 5 clear).
    cart.snoop(0x01FF, 0xF0, true);
    cart.snoop(0x01FE, 0x12, true);
    cart.snoop(0xF012, 0xD0, false);
    CHECK(sliceAt(cart, 0x1000) == 4);
    // RTS back to $Fxxx: pulls from $01FE then $01FF... the byte after $01FE is $F0.
    cart.snoop(0x01FE, 0x34, false);
    cart.snoop(0x01FF, 0xF0, false);
    CHECK(sliceAt(cart, 0x1000) == 0);
}

TEST_CASE("2600 cartridge: E7 ROM banks and RAM", "[a26cart]")
{
    auto rom = sliced(16384);
    put(rom, 0x40, {0xAD, 0xE5, 0x1F});    // LDA $1FE5 marks M Network
    auto cart = loaded(rom, Type::E7);
    cart.read(0x1FE3, 0);
    CHECK(sliceAt(cart, 0x1000) == 6);     // 2 KB bank 3 = slices 6-7
    CHECK(sliceAt(cart, 0x1A00) == 14);    // fixed: the last 1.5 KB of the last bank
    cart.read(0x1FE7, 0);                  // 1 KB RAM at $1000
    cart.write(0x1010, 0x77);
    CHECK(cart.read(0x1410, 0) == 0x77);
    cart.read(0x1FE9, 0);                  // 256-byte window 1
    cart.write(0x1820, 0x99);
    CHECK(cart.read(0x1920, 0) == 0x99);
    cart.read(0x1FE8, 0);
    CHECK(cart.read(0x1920, 0) != 0x99);
}

TEST_CASE("2600 cartridge: FA and F0", "[a26cart]")
{
    auto fa = loaded(sliced(12288), Type::FA);
    CHECK(sliceAt(fa, 0x1C00) == 11);
    fa.read(0x1FF8, 0);
    CHECK(sliceAt(fa, 0x1C00) == 3);
    fa.write(0x1001, 0x42);
    CHECK(fa.read(0x1101, 0) == 0x42);

    auto f0 = loaded(sliced(65536), Type::F0);
    CHECK(sliceAt(f0, 0x1000) == 60);
    f0.read(0x1FF0, 0);
    CHECK(sliceAt(f0, 0x1000) == 0);
    f0.read(0x1FF0, 0);
    CHECK(sliceAt(f0, 0x1000) == 4);
}

TEST_CASE("2600 cartridge: unsupported images are refused", "[a26cart]")
{
    Cartridge cart;
    std::string error;
    CHECK_FALSE(cart.load(std::vector<std::uint8_t>(10240), error));
    CHECK(error.find("DPC") != std::string::npos);
    CHECK_FALSE(cart.load(std::vector<std::uint8_t>(8448), error));
    CHECK_FALSE(cart.load(std::vector<std::uint8_t>(5000), error));
    CHECK_FALSE(cart.load({}, error));
}
