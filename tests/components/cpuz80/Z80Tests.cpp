// Z80 behaviour the instruction suites do not cover: interrupts, HALT, the EI delay, the
// LD A,I parity quirk, and the disassembler.

#include "emu/cpu/Z80.h"
#include "emu/cpu/Z80Disassembler.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct RamBus {
    std::array<std::uint8_t, 0x10000> memory{};
    std::vector<std::pair<std::uint16_t, std::uint8_t>> outputs;

    std::uint8_t read(std::uint16_t address) const { return memory[address]; }
    void write(std::uint16_t address, std::uint8_t value) { memory[address] = value; }
    std::uint8_t in(std::uint16_t) const { return 0xFF; }
    void out(std::uint16_t port, std::uint8_t value) { outputs.emplace_back(port, value); }

    void load(std::uint16_t address, std::initializer_list<std::uint8_t> bytes)
    {
        for (std::uint8_t b : bytes)
            memory[address++] = b;
    }
};

using Cpu = emu::cpu::Z80<RamBus>;

struct Machine {
    std::unique_ptr<RamBus> bus = std::make_unique<RamBus>();
    Cpu cpu{*bus};

    Machine()
    {
        cpu.powerOn();
        cpu.sp = 0xF000;
    }
};

std::string dis(std::initializer_list<std::uint8_t> bytes, std::uint16_t pc = 0)
{
    const std::vector<std::uint8_t> v(bytes);
    return emu::cpu::z80::disassemble(pc, v).text;
}

} // namespace

TEST_CASE("Z80: mode 1 interrupt pushes PC and jumps to $0038", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xFB, 0xED, 0x56, 0x00, 0x00}); // EI; IM 1; NOP; NOP
    m.cpu.step();                                        // EI
    m.cpu.setInt(true);
    REQUIRE_FALSE(m.cpu.interruptPending()); // interrupts wait until after the next instruction
    m.cpu.step();                            // IM 1
    REQUIRE(m.cpu.interruptPending());
    const auto before = m.cpu.cycles;
    m.cpu.step();
    CHECK(m.cpu.pc == 0x0038);
    CHECK(m.cpu.cycles - before == 13);
    CHECK(m.cpu.sp == 0xEFFE);
    CHECK(m.bus->memory[0xEFFE] == 0x03); // return address $0003
    CHECK(m.bus->memory[0xEFFF] == 0x00);
    CHECK_FALSE(m.cpu.iff1);
    CHECK_FALSE(m.cpu.iff2);
}

TEST_CASE("Z80: mode 2 interrupt reads the vector from I and the data bus", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xED, 0x5E, 0xFB, 0x00}); // IM 2; EI; NOP
    m.bus->load(0x3A10, {0x34, 0x12});             // vector table entry -> $1234
    m.cpu.i = 0x3A;
    m.cpu.interruptData = 0x10;
    m.cpu.step();
    m.cpu.step();
    m.cpu.step(); // NOP after EI
    m.cpu.setInt(true);
    const auto before = m.cpu.cycles;
    m.cpu.step();
    CHECK(m.cpu.pc == 0x1234);
    CHECK(m.cpu.cycles - before == 19);
}

TEST_CASE("Z80: NMI is edge-triggered, ignores IFF1 and RETN restores it", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xFB, 0x00, 0x00, 0x00}); // EI; NOP ...
    m.bus->load(0x0066, {0xED, 0x45});             // RETN
    m.cpu.step();                                  // EI
    m.cpu.step();                                  // NOP
    m.cpu.setNmi(true);
    m.cpu.step();
    CHECK(m.cpu.pc == 0x0066);
    CHECK_FALSE(m.cpu.iff1);
    CHECK(m.cpu.iff2);
    m.cpu.step(); // RETN
    CHECK(m.cpu.pc == 0x0002);
    CHECK(m.cpu.iff1);
    m.cpu.step(); // NMI still asserted: no new edge, no new interrupt
    CHECK(m.cpu.pc == 0x0003);
    m.cpu.setNmi(false);
    m.cpu.setNmi(true);
    m.cpu.step();
    CHECK(m.cpu.pc == 0x0066);
}

TEST_CASE("Z80: HALT waits for an interrupt and returns past itself", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xFB, 0x76, 0x00}); // EI; HALT; NOP
    m.bus->load(0x0038, {0xFB, 0xED, 0x4D}); // EI; RETI
    m.cpu.im = 1;
    m.cpu.step();
    m.cpu.step();
    CHECK(m.cpu.halted);
    const auto r = m.cpu.r;
    for (int i = 0; i < 10; ++i)
        m.cpu.step();
    CHECK(m.cpu.halted);
    CHECK(m.cpu.pc == 0x0002);
    CHECK(m.cpu.r == static_cast<std::uint8_t>(r + 10)); // halted M1 cycles refresh memory
    m.cpu.setInt(true);
    m.cpu.step();
    m.cpu.setInt(false);
    CHECK_FALSE(m.cpu.halted);
    CHECK(m.cpu.pc == 0x0038);
    m.cpu.step();
    m.cpu.step();
    CHECK(m.cpu.pc == 0x0002);
}

TEST_CASE("Z80: an interrupt right after LD A,I clears P/V", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xFB, 0xED, 0x57}); // EI; LD A,I
    m.cpu.im = 1;
    m.cpu.step();
    m.cpu.step();
    CHECK((m.cpu.f & Cpu::PV) != 0); // IFF2 was set
    m.cpu.setInt(true);
    m.cpu.step();
    CHECK((m.cpu.f & Cpu::PV) == 0);
}

TEST_CASE("Z80: a chain of DD/FD prefixes is one instruction", "[cpu][z80]")
{
    Machine m;
    m.bus->load(0x0000, {0xDD, 0xFD, 0xDD, 0x21, 0x34, 0x12}); // last prefix wins: LD IX,$1234
    m.cpu.step();
    CHECK(m.cpu.ix == 0x1234);
    CHECK(m.cpu.pc == 0x0006);
    CHECK(m.cpu.cycles == 4 * 3 + 10);
}

TEST_CASE("Z80: disassembler", "[cpu][z80]")
{
    CHECK(dis({0x00}) == "NOP");
    CHECK(dis({0x3E, 0x12}) == "LD A,$12");
    CHECK(dis({0x21, 0x34, 0x12}) == "LD HL,$1234");
    CHECK(dis({0xDD, 0x7E, 0xFB}) == "LD A,(IX-$05)");
    CHECK(dis({0xFD, 0x36, 0x02, 0x99}) == "LD (IY+$02),$99");
    CHECK(dis({0xDD, 0x66, 0x01}) == "LD H,(IX+$01)");
    CHECK(dis({0xDD, 0x44}) == "*LD B,IXH");
    CHECK(dis({0xCB, 0x7E}) == "BIT 7,(HL)");
    CHECK(dis({0xFD, 0xCB, 0x03, 0xC6}) == "SET 0,(IY+$03)");
    CHECK(dis({0xDD, 0xCB, 0x03, 0x00}) == "*RLC (IX+$03),B");
    CHECK(dis({0xCB, 0x30}) == "*SLL B");
    CHECK(dis({0xED, 0xB0}) == "LDIR");
    CHECK(dis({0xED, 0x71}) == "*OUT (C),0");
    CHECK(dis({0x18, 0xFE}, 0x0100) == "JR $0100");
    CHECK(dis({0x10, 0x02}, 0x0100) == "DJNZ $0104");
    CHECK(dis({0xE3}) == "EX (SP),HL");
    CHECK(dis({0xFD, 0xE9}) == "JP (IY)");
    CHECK(dis({0xD3, 0xBE}) == "OUT ($BE),A");
    CHECK(dis({0xED, 0x4D}) == "RETI");

    const std::vector<std::uint8_t> call{0xCD, 0x00, 0x10};
    const auto d = emu::cpu::z80::disassemble(0, call);
    CHECK(d.length == 3);
    CHECK(d.isCall);
    const std::vector<std::uint8_t> ddcb{0xDD, 0xCB, 0x05, 0x46};
    CHECK(emu::cpu::z80::disassemble(0, ddcb).length == 4);
    const std::vector<std::uint8_t> idx{0xFD, 0x36, 0x02, 0x99};
    CHECK(emu::cpu::z80::disassemble(0, idx).length == 4);
}

TEST_CASE("Z80: the conformance listings match their bytes", "[cpu][z80]")
{
    // tests/roms/{sms,sg}/conformance.txt are assembled by hand: every instruction line's bytes
    // must disassemble to the instruction written next to them, and fill exactly that many bytes.
    const std::string listing = GENERATE(as<std::string>{}, "sms", "sg");
    INFO("tests/roms/" << listing << "/conformance.txt");
    std::ifstream file(std::string(EMU_TEST_ROM_DIR) + "/" + listing + "/conformance.txt");
    REQUIRE(file);
    const auto normalise = [](std::string s) {
        std::string out;
        for (const char c : s)
            if (c != ' ')
                out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return out;
    };
    int checked = 0;
    std::string line;
    while (std::getline(file, line)) {
        if (line.size() < 7 || line[4] != ' ' || line[5] != ' ' ||
            line.find_first_not_of("0123456789ABCDEF") != 4)
            continue;
        const auto address = static_cast<std::uint16_t>(std::stoul(line.substr(0, 4), nullptr, 16));
        std::istringstream tokens(line.substr(6));
        std::vector<std::uint8_t> bytes;
        std::string token;
        std::string rest;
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
        if (rest.rfind(".db", 0) == 0)
            continue;
        const std::string text = rest.substr(0, rest.find(';'));
        INFO(line);
        const auto d = emu::cpu::z80::disassemble(address, bytes);
        CHECK(normalise(d.text) == normalise(text));
        CHECK(d.length == static_cast<int>(bytes.size()));
        ++checked;
    }
    CHECK(checked > 100);
}
