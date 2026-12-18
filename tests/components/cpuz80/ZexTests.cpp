// ZEXDOC and ZEXALL, Frank Cringle's Z80 instruction exercisers (GPL; downloaded at configure
// time, see tests/CMakeLists.txt). They are CP/M programs: each test runs an instruction over
// thousands of operand combinations and compares a CRC of the results (registers, memory and
// flags; ZEXALL includes the undocumented X/Y flags) with values recorded on a real Z80.
//
// The harness provides just enough CP/M: the program is loaded at $0100, BDOS calls (CALL 5)
// print characters (C = 2) and strings (C = 9), and a jump to $0000 ends the program.
//
// Each executes about 47 billion T-states (around three minutes in an optimised build), so they
// only run in optimised builds (or with EMU_RUN_SLOW_TESTS=1). ZEXALL checks everything ZEXDOC
// does plus the undocumented flags, so ZEXDOC is hidden: run it with emu_tests "[zexdoc]".

#include "emu/Util.h"
#include "emu/cpu/Z80.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#ifdef EMU_Z80_TEST_DIR

namespace {

struct CpmBus {
    std::array<std::uint8_t, 0x10000> memory{};

    std::uint8_t read(std::uint16_t address) const { return memory[address]; }
    void write(std::uint16_t address, std::uint8_t value) { memory[address] = value; }
    std::uint8_t in(std::uint16_t) const { return 0xFF; }
    void out(std::uint16_t, std::uint8_t) {}
};

bool slowTestsEnabled()
{
#ifdef NDEBUG
    return true;
#else
    const char* env = std::getenv("EMU_RUN_SLOW_TESTS");
    return env && *env && *env != '0';
#endif
}

// Runs a CP/M program and returns everything it printed.
std::string runCpm(const std::filesystem::path& file)
{
    const auto program = emu::readFile(file);
    REQUIRE(program.has_value());
    REQUIRE(program->size() < 0xE000);

    auto bus = std::make_unique<CpmBus>();
    std::copy(program->begin(), program->end(), bus->memory.begin() + 0x100);
    bus->memory[0x0005] = 0xC9; // BDOS entry: RET (the call is handled below)
    bus->memory[0x0006] = 0x00; // top of the TPA, read by the program to set up its stack
    bus->memory[0x0007] = 0xF0;

    emu::cpu::Z80<CpmBus> cpu(*bus);
    cpu.powerOn();
    cpu.pc = 0x0100;
    cpu.sp = 0xF000;

    std::string output;
    while (cpu.pc != 0x0000) {
        if (cpu.pc == 0x0005) {
            const auto c = static_cast<std::uint8_t>(cpu.bc);
            if (c == 2) {
                output += static_cast<char>(cpu.de & 0xFF);
            } else if (c == 9) {
                for (std::uint16_t a = cpu.de; bus->memory[a] != '$'; ++a)
                    output += static_cast<char>(bus->memory[a]);
            }
        }
        cpu.step();
    }
    return output;
}

void runExerciser(const char* name)
{
    if (!slowTestsEnabled())
        SKIP("takes too long in a debug build: use an optimised build or set EMU_RUN_SLOW_TESTS=1");
    const std::string output = runCpm(emu::pathFromUtf8(EMU_Z80_TEST_DIR) / name);
    INFO(output);
    CHECK(output.find("Tests complete") != std::string::npos);
    CHECK(output.find("ERROR") == std::string::npos);
}

} // namespace

TEST_CASE("Z80: ZEXDOC (documented flags)", "[.][cpu][z80][slow][zexdoc]")
{
    runExerciser("zexdoc.com");
}

TEST_CASE("Z80: ZEXALL (all flags)", "[cpu][z80][slow]")
{
    runExerciser("zexall.com");
}

#else

TEST_CASE("Z80: ZEXALL (all flags)", "[cpu][z80][slow]")
{
    SKIP("test programs not downloaded (configure with -DEMU_FETCH_TEST_ROMS=ON)");
}

#endif
