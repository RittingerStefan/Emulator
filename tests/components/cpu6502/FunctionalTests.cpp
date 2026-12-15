// Whole-program 6502 tests, downloaded at configure time (EMU_FETCH_TEST_ROMS):
//
// * Klaus Dormann's 6502 functional test (GPL-3.0): exercises every documented instruction,
//   addressing mode and flag, including decimal mode; it ends in a "JMP *" trap at $3469 on
//   success and anywhere else on failure.
// * nestest (kevtris): runs every documented and most undocumented opcodes on an NES memory
//   map. Its reference log (from Nintendulator) lists the registers and cycle count before
//   every instruction; we compare them line by line.

#include "emu/Util.h"
#include "emu/cpu/Mos6502.h"
#include "emu/cpu/Mos6502Disassembler.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifdef EMU_6502_TEST_ROM_DIR

using emu::cpu::Mos6502;
using emu::cpu::Mos6502Variant;

namespace {

std::filesystem::path romDir() { return emu::pathFromUtf8(EMU_6502_TEST_ROM_DIR); }

struct FlatBus {
    std::array<std::uint8_t, 0x10000> memory{};
    std::uint8_t read(std::uint16_t address) const { return memory[address]; }
    void write(std::uint16_t address, std::uint8_t value) { memory[address] = value; }
};

// NROM-128 memory map: 2 KiB RAM mirrored to $1FFF, 16 KiB PRG ROM at $8000 and $C000.
// Nothing else is connected; I/O registers read as $FF.
struct NesTestBus {
    std::array<std::uint8_t, 0x800> ram{};
    std::vector<std::uint8_t> prg;

    std::uint8_t read(std::uint16_t address) const
    {
        if (address < 0x2000)
            return ram[address & 0x7FF];
        if (address >= 0x8000)
            return prg[(address - 0x8000) % prg.size()];
        return 0xFF;
    }
    void write(std::uint16_t address, std::uint8_t value)
    {
        if (address < 0x2000)
            ram[address & 0x7FF] = value;
    }
};

struct LogLine {
    unsigned pc = 0, a = 0, x = 0, y = 0, p = 0, sp = 0;
    unsigned long long cycles = 0;
};

bool parseLogLine(const std::string& line, LogLine& out)
{
    const auto field = [&](const char* tag, unsigned& value) {
        const auto pos = line.find(tag);
        return pos != std::string::npos && std::sscanf(line.c_str() + pos + std::strlen(tag), "%x", &value) == 1;
    };
    if (std::sscanf(line.c_str(), "%4x", &out.pc) != 1)
        return false;
    const auto cyc = line.find("CYC:");
    return field(" A:", out.a) && field(" X:", out.x) && field(" Y:", out.y) && field(" P:", out.p) &&
           field(" SP:", out.sp) && cyc != std::string::npos &&
           std::sscanf(line.c_str() + cyc + 4, "%llu", &out.cycles) == 1;
}

} // namespace

TEST_CASE("6502: Klaus Dormann functional test", "[cpu][6502]")
{
    const auto image = emu::readFile(romDir() / "6502_functional_test.bin");
    REQUIRE(image.has_value());
    REQUIRE(image->size() == 0x10000);

    auto bus = std::make_unique<FlatBus>();
    std::copy(image->begin(), image->end(), bus->memory.begin());
    Mos6502<FlatBus> cpu(*bus);
    cpu.pc = 0x0400;

    constexpr std::uint16_t kSuccess = 0x3469;
    constexpr std::uint64_t kCycleLimit = 200'000'000;
    std::uint16_t previous = 0;
    do {
        previous = cpu.pc;
        cpu.step();
    } while (cpu.pc != previous && cpu.cycles < kCycleLimit);

    INFO("trapped at $" << std::hex << cpu.pc << " after " << std::dec << cpu.cycles
                        << " cycles; the listing (6502_functional_test.lst) shows which test failed");
    CHECK(cpu.pc == kSuccess);
}

TEST_CASE("6502: nestest matches the reference log", "[cpu][6502]")
{
    const auto rom = emu::readFile(romDir() / "nestest.nes");
    const auto log = emu::readFile(romDir() / "nestest.log");
    REQUIRE(rom.has_value());
    REQUIRE(log.has_value());
    REQUIRE(rom->size() >= 16 + 0x4000);

    auto bus = std::make_unique<NesTestBus>();
    bus->prg.assign(rom->begin() + 16, rom->begin() + 16 + 0x4000);
    Mos6502<NesTestBus> cpu(*bus, Mos6502Variant::Ricoh2A03);
    cpu.powerOn();
    REQUIRE(cpu.cycles == 7);
    cpu.pc = 0xC000; // "automation" entry point: runs all tests without the PPU

    std::istringstream lines(std::string(log->begin(), log->end()));
    std::string line;
    int lineNo = 0;
    while (std::getline(lines, line)) {
        ++lineNo;
        LogLine want;
        if (!parseLogLine(line, want))
            continue;
        const LogLine got{cpu.pc, cpu.a, cpu.x, cpu.y, cpu.p, cpu.s, cpu.cycles};
        if (got.pc != want.pc || got.a != want.a || got.x != want.x || got.y != want.y || got.p != want.p ||
            got.sp != want.sp || got.cycles != want.cycles) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "got:  %04X A:%02X X:%02X Y:%02X P:%02X SP:%02X CYC:%llu", got.pc, got.a,
                          got.x, got.y, got.p, got.sp, got.cycles);
            FAIL("nestest.log line " << lineNo << " differs\nwant: " << line << "\n" << buf);
        }
        cpu.step();
    }
    CHECK(lineNo > 8000);
    // nestest stores error codes at $02 (documented opcodes) and $03 (undocumented ones).
    CHECK(bus->ram[0x02] == 0);
    CHECK(bus->ram[0x03] == 0);
}

#else

TEST_CASE("6502: Klaus Dormann functional test", "[cpu][6502]")
{
    SKIP("test ROMs not downloaded (configure with -DEMU_FETCH_TEST_ROMS=ON)");
}

#endif
