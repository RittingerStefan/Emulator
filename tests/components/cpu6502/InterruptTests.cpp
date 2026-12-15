// Interrupt and reset behaviour of the 6502 core. SingleStepTests never raise interrupts, so
// the timing rules are checked here with small hand-written programs.

#include "emu/State.h"
#include "emu/cpu/Mos6502.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <initializer_list>
#include <memory>

using emu::cpu::Mos6502;

namespace {

constexpr std::uint16_t kProgram = 0x8000;
constexpr std::uint16_t kNmiHandler = 0x9000;
constexpr std::uint16_t kIrqHandler = 0x9100;

// Flat RAM; can raise the IRQ / NMI line when a given cycle is reached, i.e. in the middle of
// an instruction.
struct TestBus {
    std::array<std::uint8_t, 0x10000> memory{};
    Mos6502<TestBus>* cpu = nullptr;
    std::uint64_t cycle = 0;
    std::uint64_t irqAt = ~0ull;
    std::uint64_t nmiAt = ~0ull;

    void tick()
    {
        ++cycle;
        if (cycle == irqAt)
            cpu->setIrq(true);
        if (cycle == nmiAt)
            cpu->setNmi(true);
    }
    std::uint8_t read(std::uint16_t address)
    {
        tick();
        return memory[address];
    }
    void write(std::uint16_t address, std::uint8_t value)
    {
        tick();
        memory[address] = value;
    }
};

struct Machine {
    std::unique_ptr<TestBus> bus = std::make_unique<TestBus>();
    Mos6502<TestBus> cpu{*bus};

    explicit Machine(std::initializer_list<std::uint8_t> program)
    {
        bus->cpu = &cpu;
        auto& m = bus->memory;
        std::copy(program.begin(), program.end(), m.begin() + kProgram);
        m[0xFFFA] = kNmiHandler & 0xFF;
        m[0xFFFB] = kNmiHandler >> 8;
        m[0xFFFC] = kProgram & 0xFF;
        m[0xFFFD] = kProgram >> 8;
        m[0xFFFE] = kIrqHandler & 0xFF;
        m[0xFFFF] = kIrqHandler >> 8;
        m[kNmiHandler] = 0xEA; // NOP
        m[kIrqHandler] = 0xEA;
        cpu.powerOn();
    }

    std::uint8_t stack(int offset) const { return bus->memory[0x100u + static_cast<std::uint8_t>(cpu.s + offset)]; }
};

using C = Mos6502<TestBus>;

} // namespace

TEST_CASE("6502: power-on runs the reset sequence")
{
    Machine m({0xEA});
    CHECK(m.cpu.pc == kProgram);
    CHECK(m.cpu.s == 0xFD);
    CHECK(m.cpu.p == (C::U | C::I));
    CHECK(m.cpu.cycles == 7);
    CHECK(m.bus->memory[0x1FF] == 0); // the reset "pushes" are reads
}

TEST_CASE("6502: IRQ is taken after the current instruction when not masked")
{
    Machine m({0x58, 0xEA, 0xEA, 0xEA}); // CLI; NOP; NOP; NOP
    m.cpu.step();                        // CLI
    m.cpu.setIrq(true);
    m.cpu.step(); // NOP
    const auto before = m.cpu.cycles;
    m.cpu.step(); // interrupt sequence
    CHECK(m.cpu.cycles - before == 7);
    CHECK(m.cpu.pc == kIrqHandler);
    CHECK((m.cpu.p & C::I) != 0);
    CHECK(m.stack(1) == (C::U)); // pushed P: B clear, I was clear
    CHECK(m.stack(2) == 0x02);   // return address $8002
    CHECK(m.stack(3) == 0x80);
}

TEST_CASE("6502: IRQ is ignored while I is set")
{
    Machine m({0xEA, 0xEA, 0xEA});
    m.cpu.setIrq(true);
    for (int i = 0; i < 3; ++i)
        m.cpu.step();
    CHECK(m.cpu.pc == kProgram + 3);
}

TEST_CASE("6502: CLI takes effect one instruction late")
{
    Machine m({0x58, 0xEA, 0xEA}); // CLI; NOP; NOP
    m.cpu.setIrq(true);
    m.cpu.step(); // CLI
    CHECK(m.cpu.pc == kProgram + 1);
    m.cpu.step(); // NOP still runs
    CHECK(m.cpu.pc == kProgram + 2);
    m.cpu.step(); // now the IRQ
    CHECK(m.cpu.pc == kIrqHandler);
}

TEST_CASE("6502: an IRQ pending during SEI is still taken, with I set on the stack")
{
    Machine m({0x58, 0xEA, 0x78, 0xEA}); // CLI; NOP; SEI; NOP
    m.cpu.step();
    m.cpu.step();
    m.bus->irqAt = m.bus->cycle + 1; // during the SEI opcode fetch
    m.cpu.step();                    // SEI
    m.cpu.step();                    // IRQ, despite I now being set
    CHECK(m.cpu.pc == kIrqHandler);
    CHECK((m.stack(1) & C::I) != 0);
}

TEST_CASE("6502: NMI is edge-triggered")
{
    Machine m({0xEA, 0xEA, 0xEA, 0xEA});
    m.cpu.setNmi(true);
    m.cpu.step(); // NOP
    m.cpu.step(); // NMI
    CHECK(m.cpu.pc == kNmiHandler);
    m.cpu.step(); // handler NOP; the line is still asserted but there is no new edge
    CHECK(m.cpu.pc == kNmiHandler + 1);

    m.cpu.setNmi(false);
    m.cpu.pc = kProgram;
    m.cpu.step();
    m.cpu.setNmi(true);
    m.cpu.step();
    m.cpu.step();
    CHECK(m.cpu.pc == kNmiHandler);
}

TEST_CASE("6502: NMI arriving during BRK hijacks its vector")
{
    Machine m({0x00, 0x00}); // BRK
    m.bus->nmiAt = m.bus->cycle + 3; // during the PCH push
    m.cpu.step();
    CHECK(m.cpu.pc == kNmiHandler);
    CHECK((m.stack(1) & C::B) != 0); // still pushed as a BRK
}

TEST_CASE("6502: a taken branch without page crossing delays an IRQ by one instruction")
{
    // CLI; NOP; BNE +0 (taken, Z is clear after reset); NOP; NOP
    Machine m({0x58, 0xEA, 0xD0, 0x00, 0xEA, 0xEA});
    m.cpu.p &= static_cast<std::uint8_t>(~C::Z);
    m.cpu.step();
    m.cpu.step();
    m.bus->irqAt = m.bus->cycle + 2; // asserted during the branch's operand fetch
    m.cpu.step();                    // BNE
    CHECK(m.cpu.pc == kProgram + 4);
    m.cpu.step(); // the NOP after the branch still runs
    CHECK(m.cpu.pc == kProgram + 5);
    m.cpu.step();
    CHECK(m.cpu.pc == kIrqHandler);
}

TEST_CASE("6502: JAM halts the CPU until reset")
{
    Machine m({0x02});
    m.cpu.step();
    CHECK(m.cpu.jammed());
    const auto pc = m.cpu.pc;
    m.cpu.step();
    m.cpu.step();
    CHECK(m.cpu.pc == pc);
    m.cpu.reset();
    CHECK_FALSE(m.cpu.jammed());
    CHECK(m.cpu.pc == kProgram);
}

TEST_CASE("6502: state round-trips, including pending interrupts")
{
    Machine m({0x58, 0xEA, 0xEA, 0xEA, 0xEA});
    m.cpu.step();
    m.cpu.setNmi(true);
    m.cpu.step();

    emu::StateWriter w;
    C::serialize(m.cpu, w);

    Machine copy({});
    emu::StateReader r(w.data());
    C::serialize(copy.cpu, r);
    copy.bus->memory = m.bus->memory;
    CHECK(r.atEnd());

    m.cpu.step();
    copy.cpu.step();
    CHECK(copy.cpu.pc == kNmiHandler);
    CHECK(copy.cpu.pc == m.cpu.pc);
    CHECK(copy.cpu.cycles == m.cpu.cycles);
}
