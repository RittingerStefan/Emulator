// Runs Timendus' CHIP-8 test suite (https://github.com/Timendus/chip8-test-suite) and compares
// the final screen against a known-good hash. The ROMs are GPL-3.0, so they are downloaded
// at configure time (EMU_FETCH_TEST_ROMS) instead of being stored in this repository.
//
// The expected hashes were recorded after checking by eye that every result on screen is
// a pass. To look at the screens yourself, set EMU_TEST_DUMP=<folder> and run the tests:
// each ROM's final frame is written there as a .ppm image.

#include "Chip8System.h"

#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <string>

#ifdef EMU_CHIP8_TEST_SUITE_DIR

using emu::systems::chip8::Chip8System;

namespace {

struct SuiteCase {
    const char* rom;
    int profile;
    std::uint8_t autoSelect; // value poked at 0x1FF to skip the ROM's menu (0 = none)
    int frames;
    std::uint64_t expectedHash;
};

std::uint64_t runSuiteRom(const SuiteCase& c)
{
    const auto path = std::filesystem::path(EMU_CHIP8_TEST_SUITE_DIR) / c.rom;
    const auto rom = emu::readFile(path);
    INFO("missing " << path.string());
    REQUIRE(rom.has_value());

    Chip8System system;
    system.setOption("profile", c.profile);
    REQUIRE(system.loadRom(*rom, {}).ok);
    if (c.autoSelect)
        system.machine().memory[0x1FF] = c.autoSelect;

    for (int f = 0; f < c.frames; ++f)
        system.runFrame();

    if (const char* dump = std::getenv("EMU_TEST_DUMP")) {
        const std::string name = std::string(c.rom) + ".p" + std::to_string(c.profile) + ".ppm";
        emu::writePpm(std::filesystem::path(dump) / name, system.frame());
    }
    return emu::hashFrame(system.frame());
}

} // namespace

TEST_CASE("chip8: Timendus test suite")
{
    // 0x1FF auto-select values: 1 = CHIP-8, 2 = SUPER-CHIP (modern).
    static const SuiteCase kCases[] = {
        {"1-chip8-logo.ch8", Chip8System::CosmacVip, 0, 60, 0x12403c1ea52513c5},
        {"2-ibm-logo.ch8", Chip8System::CosmacVip, 0, 60, 0x078590d44524a005},
        {"3-corax+.ch8", Chip8System::CosmacVip, 0, 120, 0xddd7228e92accfe5},
        {"4-flags.ch8", Chip8System::CosmacVip, 0, 240, 0xa4b4324eab2667c5},
        {"5-quirks.ch8", Chip8System::CosmacVip, 1, 900, 0xea1be4831d905505},
        {"3-corax+.ch8", Chip8System::Modern, 0, 120, 0xddd7228e92accfe5},
        {"4-flags.ch8", Chip8System::Modern, 0, 240, 0xa4b4324eab2667c5},
        {"5-quirks.ch8", Chip8System::Modern, 2, 900, 0xc5c0da852f9cba05},
    };

    for (const auto& c : kCases) {
        DYNAMIC_SECTION(c.rom << " (profile " << c.profile << ")")
        {
            const std::uint64_t hash = runSuiteRom(c);
            if (c.expectedHash == 0) {
                WARN(c.rom << ": no expected hash recorded yet; actual " << std::hex << hash);
            } else {
                CHECK(hash == c.expectedHash);
            }
        }
    }
}

#else

TEST_CASE("chip8: Timendus test suite")
{
    SKIP("test ROMs not downloaded (configure with -DEMU_FETCH_TEST_ROMS=ON)");
}

#endif
