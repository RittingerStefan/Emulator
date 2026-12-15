// Tom Harte's SingleStepTests for the 6502 (https://github.com/SingleStepTests/65x02, MIT):
// 10,000 randomised cases per opcode, each checked register by register, memory byte by
// memory byte and bus cycle by bus cycle.
//
// The suite is ~1.1 GB, so it is not downloaded by default. Either configure with
// -DEMU_FETCH_6502_TESTS=ON, or point EMU_SST_65X02_DIR (CMake cache variable or environment
// variable) at a checkout of the repository. Without it these tests are skipped.
//
// <dir>/6502/v1/xx.json    NMOS 6502, run against Mos6502Variant::Nmos
// <dir>/nes6502/v1/xx.json 2A03 (no decimal mode); only the files present are run

#include "../../support/JsonCursor.h"

#include "emu/Util.h"
#include "emu/cpu/Mos6502.h"
#include "emu/cpu/Mos6502Disassembler.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using emu::cpu::Mos6502;
using emu::cpu::Mos6502Variant;
using emu::test::JsonCursor;

namespace {

std::optional<std::filesystem::path> suiteDir()
{
    if (const char* env = std::getenv("EMU_SST_65X02_DIR"); env && *env)
        return emu::pathFromUtf8(env);
#ifdef EMU_SST_65X02_DIR
    return emu::pathFromUtf8(EMU_SST_65X02_DIR);
#else
    return std::nullopt;
#endif
}

struct BusCycle {
    std::uint16_t address = 0;
    std::uint8_t value = 0;
    bool write = false;
    bool operator==(const BusCycle&) const = default;
};

struct CpuSnapshot {
    std::uint16_t pc = 0;
    std::uint8_t s = 0, a = 0, x = 0, y = 0, p = 0;
    std::vector<std::pair<std::uint16_t, std::uint8_t>> ram;
};

struct TestCase {
    std::string_view name;
    CpuSnapshot initial;
    CpuSnapshot final;
    std::vector<BusCycle> cycles;
};

// Flat 64 KiB of RAM that records every bus access.
struct RecordingBus {
    std::array<std::uint8_t, 0x10000> memory{};
    std::vector<BusCycle> log;

    std::uint8_t read(std::uint16_t address)
    {
        const std::uint8_t value = memory[address];
        log.push_back({address, value, false});
        return value;
    }
    void write(std::uint16_t address, std::uint8_t value)
    {
        memory[address] = value;
        log.push_back({address, value, true});
    }
};

void readSnapshot(JsonCursor& json, CpuSnapshot& out)
{
    out.ram.clear();
    json.object([&](std::string_view key) {
        if (key == "ram") {
            json.array([&] {
                json.expect('[');
                const auto address = static_cast<std::uint16_t>(json.number());
                json.expect(',');
                const auto value = static_cast<std::uint8_t>(json.number());
                json.expect(']');
                out.ram.emplace_back(address, value);
            });
            return;
        }
        const auto value = json.number();
        if (key == "pc")
            out.pc = static_cast<std::uint16_t>(value);
        else if (key == "s")
            out.s = static_cast<std::uint8_t>(value);
        else if (key == "a")
            out.a = static_cast<std::uint8_t>(value);
        else if (key == "x")
            out.x = static_cast<std::uint8_t>(value);
        else if (key == "y")
            out.y = static_cast<std::uint8_t>(value);
        else if (key == "p")
            out.p = static_cast<std::uint8_t>(value);
    });
}

void readTestCase(JsonCursor& json, TestCase& out)
{
    out.cycles.clear();
    json.object([&](std::string_view key) {
        if (key == "name") {
            out.name = json.string();
        } else if (key == "initial") {
            readSnapshot(json, out.initial);
        } else if (key == "final") {
            readSnapshot(json, out.final);
        } else if (key == "cycles") {
            json.array([&] {
                BusCycle c;
                json.expect('[');
                c.address = static_cast<std::uint16_t>(json.number());
                json.expect(',');
                c.value = static_cast<std::uint8_t>(json.number());
                json.expect(',');
                c.write = json.string() == "write";
                json.expect(']');
                out.cycles.push_back(c);
            });
        } else {
            json.skip();
        }
    });
}

std::string hex(unsigned value, int digits)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%0*X", digits, value);
    return buf;
}

std::string describe(const std::vector<BusCycle>& cycles)
{
    std::string s;
    for (const auto& c : cycles)
        s += "  " + hex(c.address, 4) + (c.write ? " W " : " R ") + hex(c.value, 2) + "\n";
    return s;
}

// Runs one case; returns an empty string on success, otherwise a description of the mismatch.
std::string runCase(const TestCase& t, Mos6502Variant variant, RecordingBus& bus)
{
    for (const auto& [address, value] : t.initial.ram)
        bus.memory[address] = value;
    bus.log.clear();

    Mos6502<RecordingBus> cpu(bus, variant);
    cpu.pc = t.initial.pc;
    cpu.s = t.initial.s;
    cpu.a = t.initial.a;
    cpu.x = t.initial.x;
    cpu.y = t.initial.y;
    cpu.p = t.initial.p;

    cpu.step();
    // A JAM opcode keeps the bus busy forever; the test lists a fixed number of cycles.
    while (cpu.jammed() && bus.log.size() < t.cycles.size())
        cpu.step();

    std::ostringstream err;
    const auto reg = [&](const char* name, unsigned got, unsigned want, int digits) {
        if (got != want)
            err << "  " << name << ": got " << hex(got, digits) << ", want " << hex(want, digits) << "\n";
    };
    reg("PC", cpu.pc, t.final.pc, 4);
    reg("S", cpu.s, t.final.s, 2);
    reg("A", cpu.a, t.final.a, 2);
    reg("X", cpu.x, t.final.x, 2);
    reg("Y", cpu.y, t.final.y, 2);
    reg("P", cpu.p, t.final.p, 2);
    for (const auto& [address, value] : t.final.ram)
        if (bus.memory[address] != value)
            err << "  [" << hex(address, 4) << "]: got " << hex(bus.memory[address], 2) << ", want " << hex(value, 2) << "\n";
    if (bus.log != t.cycles)
        err << "  bus cycles: got\n" << describe(bus.log) << "  want\n" << describe(t.cycles);

    // Leave memory clean for the next case.
    for (const auto& [address, value] : t.initial.ram)
        bus.memory[address] = 0;
    for (const auto& c : bus.log)
        bus.memory[c.address] = 0;

    return err.str();
}

struct FileResult {
    int cases = 0;
    int failures = 0;
    std::string firstFailure;
};

FileResult runFile(const std::filesystem::path& path, Mos6502Variant variant)
{
    FileResult result;
    const auto data = emu::readFile(path);
    if (!data) {
        result.failures = 1;
        result.firstFailure = "cannot read " + path.string();
        return result;
    }
    const std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());

    auto bus = std::make_unique<RecordingBus>();
    JsonCursor json(text);
    TestCase t;
    json.array([&] {
        readTestCase(json, t);
        ++result.cases;
        if (std::string err = runCase(t, variant, *bus); !err.empty()) {
            if (result.failures++ == 0) {
                std::vector<std::uint8_t> bytes;
                for (int i = 0; i < 3; ++i)
                    for (const auto& [address, value] : t.initial.ram)
                        if (address == static_cast<std::uint16_t>(t.initial.pc + i))
                            bytes.push_back(value);
                const auto dis = emu::cpu::m6502::disassemble(t.initial.pc, bytes);
                result.firstFailure = "case \"" + std::string(t.name) + "\" (" + dis.text + ")\n" + err;
            }
        }
    });
    return result;
}

void runSuite(const char* subdir, Mos6502Variant variant)
{
    const auto root = suiteDir();
    if (!root)
        SKIP("SingleStepTests not available (configure with -DEMU_FETCH_6502_TESTS=ON or set EMU_SST_65X02_DIR)");
    const auto dir = *root / subdir / "v1";
    INFO("suite folder: " << dir.string());
    REQUIRE(std::filesystem::is_directory(dir));

    int files = 0;
    for (int opcode = 0; opcode < 256; ++opcode) {
        char name[8];
        std::snprintf(name, sizeof name, "%02x", opcode);
        const auto file = dir / (std::string(name) + ".json");
        if (!std::filesystem::exists(file))
            continue;
        ++files;
        const FileResult r = runFile(file, variant);
        if (r.failures != 0)
            FAIL_CHECK("opcode " << name << ": " << r.failures << " of " << r.cases
                                 << " cases fail; first:\n"
                                 << r.firstFailure);
    }
    CHECK(files > 0);
}

} // namespace

TEST_CASE("6502: SingleStepTests, NMOS 6502", "[cpu][6502][sst]")
{
    runSuite("6502", Mos6502Variant::Nmos);
}

TEST_CASE("6502: SingleStepTests, Ricoh 2A03", "[cpu][6502][sst]")
{
    runSuite("nes6502", Mos6502Variant::Ricoh2A03);
}
