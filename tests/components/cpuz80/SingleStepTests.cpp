// SingleStepTests for the Z80 (https://github.com/SingleStepTests/z80, MIT): 1,000 randomised
// cases for each of the 1,604 instruction forms (prefixes included), checked register by
// register (including MEMPTR, Q, IFF1/2 and the EI / LD A,I state), memory byte by byte, I/O
// port by port, and for every memory and I/O access the exact T-state it happens on.
//
// The suite is ~1.4 GB, so it is not downloaded by default. Either configure with
// -DEMU_FETCH_Z80_TESTS=ON, or point EMU_SST_Z80_DIR (CMake cache variable or environment
// variable) at a checkout of the repository. Without it these tests are skipped.

#include "../../support/JsonCursor.h"

#include "emu/Util.h"
#include "emu/cpu/Z80.h"
#include "emu/cpu/Z80Disassembler.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using emu::test::JsonCursor;

namespace {

std::optional<std::filesystem::path> suiteDir()
{
    if (const char* env = std::getenv("EMU_SST_Z80_DIR"); env && *env)
        return emu::pathFromUtf8(env);
#ifdef EMU_SST_Z80_DIR
    return emu::pathFromUtf8(EMU_SST_Z80_DIR);
#else
    return std::nullopt;
#endif
}

enum class Access : std::uint8_t { MemRead, MemWrite, IoRead, IoWrite };

struct BusAccess {
    Access kind = Access::MemRead;
    std::uint16_t address = 0;
    std::uint8_t value = 0;
    std::uint64_t tState = 0; // T-state (from the start of the instruction) of /RD or /WR
    bool operator==(const BusAccess&) const = default;
};

struct Snapshot {
    std::uint16_t pc = 0, sp = 0, ix = 0, iy = 0, wz = 0, af2 = 0, bc2 = 0, de2 = 0, hl2 = 0;
    std::uint8_t a = 0, f = 0, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0, i = 0, r = 0, im = 0, q = 0;
    bool iff1 = false, iff2 = false, ei = false, p = false;
    std::vector<std::pair<std::uint16_t, std::uint8_t>> ram;
};

struct PortValue {
    std::uint16_t port = 0;
    std::uint8_t value = 0;
    bool write = false;
};

struct TestCase {
    std::string_view name;
    Snapshot initial;
    Snapshot final;
    std::vector<BusAccess> accesses; // derived from the per-T-state pin trace
    std::size_t tStates = 0;
    std::vector<PortValue> ports;
};

struct Z80TestBus;
using Cpu = emu::cpu::Z80<Z80TestBus>;

// Flat 64 KiB of RAM; I/O reads answer from the test's port list. Records every access.
struct Z80TestBus {
    std::array<std::uint8_t, 0x10000> memory{};
    std::vector<BusAccess> log;
    const std::vector<PortValue>* ports = nullptr;
    std::size_t nextPort = 0;
    const Cpu* cpu = nullptr;
    std::uint64_t start = 0;

    std::uint64_t now() const { return cpu->cycles - start; }

    std::uint8_t read(std::uint16_t address)
    {
        log.push_back({Access::MemRead, address, memory[address], now()});
        return memory[address];
    }
    void write(std::uint16_t address, std::uint8_t value)
    {
        memory[address] = value;
        log.push_back({Access::MemWrite, address, value, now()});
    }
    std::uint8_t in(std::uint16_t port)
    {
        std::uint8_t value = 0xFF;
        while (nextPort < ports->size()) {
            const PortValue& p = (*ports)[nextPort++];
            if (!p.write) {
                value = p.value;
                break;
            }
        }
        log.push_back({Access::IoRead, port, value, now()});
        return value;
    }
    void out(std::uint16_t port, std::uint8_t value) { log.push_back({Access::IoWrite, port, value, now()}); }
};

void readSnapshot(JsonCursor& json, Snapshot& out)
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
        const auto v = json.number();
        const auto u8 = static_cast<std::uint8_t>(v);
        const auto u16 = static_cast<std::uint16_t>(v);
        if (key == "pc") out.pc = u16;
        else if (key == "sp") out.sp = u16;
        else if (key == "ix") out.ix = u16;
        else if (key == "iy") out.iy = u16;
        else if (key == "wz") out.wz = u16;
        else if (key == "af_") out.af2 = u16;
        else if (key == "bc_") out.bc2 = u16;
        else if (key == "de_") out.de2 = u16;
        else if (key == "hl_") out.hl2 = u16;
        else if (key == "a") out.a = u8;
        else if (key == "f") out.f = u8;
        else if (key == "b") out.b = u8;
        else if (key == "c") out.c = u8;
        else if (key == "d") out.d = u8;
        else if (key == "e") out.e = u8;
        else if (key == "h") out.h = u8;
        else if (key == "l") out.l = u8;
        else if (key == "i") out.i = u8;
        else if (key == "r") out.r = u8;
        else if (key == "im") out.im = u8;
        else if (key == "q") out.q = u8;
        else if (key == "iff1") out.iff1 = v != 0;
        else if (key == "iff2") out.iff2 = v != 0;
        else if (key == "ei") out.ei = v != 0;
        else if (key == "p") out.p = v != 0;
    });
}

// Turns the pin trace into accesses: /RD or /WR together with /MREQ or /IORQ marks the access;
// read data is on the bus one T-state later.
void readCycles(JsonCursor& json, TestCase& out)
{
    struct Tick {
        std::uint16_t address = 0;
        int value = -1;
        std::string_view pins;
    };
    std::vector<Tick> ticks;
    json.array([&] {
        Tick t;
        json.expect('[');
        t.address = static_cast<std::uint16_t>(json.number());
        json.expect(',');
        if (json.peek() == 'n')
            json.skip();
        else
            t.value = static_cast<int>(json.number());
        json.expect(',');
        t.pins = json.string();
        json.expect(']');
        ticks.push_back(t);
    });
    out.tStates = ticks.size();
    out.accesses.clear();
    for (std::size_t i = 0; i < ticks.size(); ++i) {
        const std::string_view pins = ticks[i].pins;
        if (pins.size() < 4)
            continue;
        const bool rd = pins[0] == 'r', wr = pins[1] == 'w', mreq = pins[2] == 'm', iorq = pins[3] == 'i';
        if (!(rd || wr) || !(mreq || iorq))
            continue;
        BusAccess a;
        a.address = ticks[i].address;
        a.tState = i;
        a.kind = mreq ? (rd ? Access::MemRead : Access::MemWrite) : (rd ? Access::IoRead : Access::IoWrite);
        const int value = rd ? (i + 1 < ticks.size() ? ticks[i + 1].value : -1) : ticks[i].value;
        a.value = static_cast<std::uint8_t>(value < 0 ? 0 : value);
        out.accesses.push_back(a);
    }
}

void readTestCase(JsonCursor& json, TestCase& out)
{
    out.ports.clear();
    json.object([&](std::string_view key) {
        if (key == "name") {
            out.name = json.string();
        } else if (key == "initial") {
            readSnapshot(json, out.initial);
        } else if (key == "final") {
            readSnapshot(json, out.final);
        } else if (key == "cycles") {
            readCycles(json, out);
        } else if (key == "ports") {
            json.array([&] {
                PortValue p;
                json.expect('[');
                p.port = static_cast<std::uint16_t>(json.number());
                json.expect(',');
                p.value = static_cast<std::uint8_t>(json.number());
                json.expect(',');
                p.write = json.string() == "w";
                json.expect(']');
                out.ports.push_back(p);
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

std::string describe(const std::vector<BusAccess>& accesses)
{
    static constexpr const char* kKinds[] = {"MR", "MW", "IR", "IW"};
    std::string s;
    for (const auto& a : accesses)
        s += "  T" + std::to_string(a.tState) + " " + kKinds[static_cast<int>(a.kind)] + " " + hex(a.address, 4) +
             " " + hex(a.value, 2) + "\n";
    return s;
}

void setState(Cpu& cpu, const Snapshot& s)
{
    cpu.pc = s.pc;
    cpu.sp = s.sp;
    cpu.ix = s.ix;
    cpu.iy = s.iy;
    cpu.wz = s.wz;
    cpu.af2 = s.af2;
    cpu.bc2 = s.bc2;
    cpu.de2 = s.de2;
    cpu.hl2 = s.hl2;
    cpu.a = s.a;
    cpu.f = s.f;
    cpu.bc = static_cast<std::uint16_t>((s.b << 8) | s.c);
    cpu.de = static_cast<std::uint16_t>((s.d << 8) | s.e);
    cpu.hl = static_cast<std::uint16_t>((s.h << 8) | s.l);
    cpu.i = s.i;
    cpu.r = s.r;
    cpu.im = s.im;
    cpu.q = s.q;
    cpu.iff1 = s.iff1;
    cpu.iff2 = s.iff2;
    cpu.afterEi = s.ei;
    cpu.afterLdAir = s.p;
}

std::string runCase(const TestCase& t, Z80TestBus& bus)
{
    for (const auto& [address, value] : t.initial.ram)
        bus.memory[address] = value;
    bus.log.clear();
    bus.ports = &t.ports;
    bus.nextPort = 0;

    Cpu cpu(bus);
    bus.cpu = &cpu;
    setState(cpu, t.initial);
    bus.start = cpu.cycles;
    cpu.step();

    std::ostringstream err;
    const auto reg = [&](const char* name, unsigned got, unsigned want, int digits) {
        if (got != want)
            err << "  " << name << ": got " << hex(got, digits) << ", want " << hex(want, digits) << "\n";
    };
    const Snapshot& w = t.final;
    reg("PC", cpu.pc, w.pc, 4);
    reg("SP", cpu.sp, w.sp, 4);
    reg("A", cpu.a, w.a, 2);
    reg("F", cpu.f, w.f, 2);
    reg("BC", cpu.bc, static_cast<unsigned>((w.b << 8) | w.c), 4);
    reg("DE", cpu.de, static_cast<unsigned>((w.d << 8) | w.e), 4);
    reg("HL", cpu.hl, static_cast<unsigned>((w.h << 8) | w.l), 4);
    reg("IX", cpu.ix, w.ix, 4);
    reg("IY", cpu.iy, w.iy, 4);
    reg("AF'", cpu.af2, w.af2, 4);
    reg("BC'", cpu.bc2, w.bc2, 4);
    reg("DE'", cpu.de2, w.de2, 4);
    reg("HL'", cpu.hl2, w.hl2, 4);
    reg("I", cpu.i, w.i, 2);
    reg("R", cpu.r, w.r, 2);
    reg("WZ", cpu.wz, w.wz, 4);
    reg("IM", cpu.im, w.im, 1);
    reg("Q", cpu.q, w.q, 2);
    reg("IFF1", cpu.iff1, w.iff1, 1);
    reg("IFF2", cpu.iff2, w.iff2, 1);
    reg("EI", cpu.afterEi, w.ei, 1);
    reg("P", cpu.afterLdAir, w.p, 1);
    reg("T-states", static_cast<unsigned>(cpu.cycles - bus.start), static_cast<unsigned>(t.tStates), 1);
    for (const auto& [address, value] : w.ram)
        if (bus.memory[address] != value)
            err << "  [" << hex(address, 4) << "]: got " << hex(bus.memory[address], 2) << ", want " << hex(value, 2)
                << "\n";
    if (bus.log != t.accesses)
        err << "  bus accesses: got\n" << describe(bus.log) << "  want\n" << describe(t.accesses);

    for (const auto& [address, value] : t.initial.ram)
        bus.memory[address] = 0;
    for (const auto& a : bus.log)
        if (a.kind == Access::MemWrite)
            bus.memory[a.address] = 0;
    return err.str();
}

struct FileResult {
    int cases = 0;
    int failures = 0;
    std::string firstFailure;
};

FileResult runFile(const std::filesystem::path& path)
{
    FileResult result;
    const auto data = emu::readFile(path);
    if (!data) {
        result.failures = 1;
        result.firstFailure = "cannot read " + path.string();
        return result;
    }
    const std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());

    auto bus = std::make_unique<Z80TestBus>();
    JsonCursor json(text);
    TestCase t;
    json.array([&] {
        readTestCase(json, t);
        ++result.cases;
        if (std::string err = runCase(t, *bus); !err.empty()) {
            if (result.failures++ == 0) {
                std::vector<std::uint8_t> bytes;
                for (int i = 0; i < 4; ++i)
                    for (const auto& [address, value] : t.initial.ram)
                        if (address == static_cast<std::uint16_t>(t.initial.pc + i))
                            bytes.push_back(value);
                const auto dis = emu::cpu::z80::disassemble(t.initial.pc, bytes);
                result.firstFailure = "case \"" + std::string(t.name) + "\" (" + dis.text + ")\n" + err;
            }
        }
    });
    return result;
}

void runGroup(std::string_view prefix)
{
    const auto root = suiteDir();
    if (!root)
        SKIP("Z80 SingleStepTests not available (configure with -DEMU_FETCH_Z80_TESTS=ON or set EMU_SST_Z80_DIR)");
    const auto dir = *root / "v1";
    INFO("suite folder: " << dir.string());
    REQUIRE(std::filesystem::is_directory(dir));

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::string stem = entry.path().stem().string();
        // Group by prefix: "" = unprefixed (two hex digits), otherwise "cb", "dd", "dd cb __", ...
        const auto space = stem.rfind(' ');
        const std::string group = space == std::string::npos ? "" : stem.substr(0, space);
        if (entry.path().extension() == ".json" && group == prefix)
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        const FileResult r = runFile(file);
        if (r.failures != 0)
            FAIL_CHECK(file.stem().string() << ": " << r.failures << " of " << r.cases << " cases fail; first:\n"
                                            << r.firstFailure);
    }
    CHECK(!files.empty());
}

} // namespace

TEST_CASE("Z80: SingleStepTests, unprefixed", "[cpu][z80][sst]") { runGroup(""); }
TEST_CASE("Z80: SingleStepTests, CB", "[cpu][z80][sst]") { runGroup("cb"); }
TEST_CASE("Z80: SingleStepTests, ED", "[cpu][z80][sst]") { runGroup("ed"); }
TEST_CASE("Z80: SingleStepTests, DD", "[cpu][z80][sst]") { runGroup("dd"); }
TEST_CASE("Z80: SingleStepTests, FD", "[cpu][z80][sst]") { runGroup("fd"); }
TEST_CASE("Z80: SingleStepTests, DDCB", "[cpu][z80][sst]") { runGroup("dd cb __"); }
TEST_CASE("Z80: SingleStepTests, FDCB", "[cpu][z80][sst]") { runGroup("fd cb __"); }
