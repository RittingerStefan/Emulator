#pragma once

// Cycle-accurate NMOS 6502 core, shared by every 6502-based system (NES 2A03, Atari 2600 6507,
// ...). It is a template over the system's bus so that memory accesses inline.
//
// Timing model: every call to Bus::read / Bus::write is exactly one CPU cycle, including the
// dummy reads and writes the real chip performs (they matter: reading a PPU register has side
// effects, MMC1 ignores back-to-back writes, ...). The bus advances the rest of the machine
// (video, audio, timers) inside those calls, and may stall the CPU there too (DMA, RDY line)
// by running extra cycles before servicing the access.
//
// Interrupts are sampled at the end of every cycle; an interrupt is taken after the current
// instruction if it was pending at the end of the instruction's second-to-last cycle. This
// reproduces the CLI/SEI/PLP one-instruction delay, NMI hijacking BRK, and the "taken branch
// delays an IRQ" quirk.
//
// Validated against Tom Harte's SingleStepTests (every opcode, cycle by cycle), Klaus Dormann's
// functional test and nestest; see tests/components/cpu6502/.

#include "emu/cpu/Mos6502Opcodes.h"

#include <concepts>
#include <cstdint>

namespace emu::cpu {

template <class T>
concept Mos6502Bus = requires(T& bus, std::uint16_t address, std::uint8_t value) {
    { bus.read(address) } -> std::convertible_to<std::uint8_t>;
    bus.write(address, value);
};

enum class Mos6502Variant : std::uint8_t {
    Nmos,      // MOS 6502 / 6507 / 6510
    Ricoh2A03, // NES / Famicom: identical except that decimal mode is disconnected
};

// Not constrained with Mos6502Bus directly: a bus usually holds a pointer to its CPU, and
// naming Mos6502<Bus> inside an incomplete Bus must stay possible. The constructor checks it.
template <class Bus>
class Mos6502 {
public:
    enum Flag : std::uint8_t {
        C = 0x01, // carry
        Z = 0x02, // zero
        I = 0x04, // IRQ disable
        D = 0x08, // decimal mode
        B = 0x10, // only exists on the stack: set by PHP/BRK, clear for IRQ/NMI
        U = 0x20, // unused, always reads as 1
        V = 0x40, // overflow
        N = 0x80, // negative
    };

    static constexpr std::uint16_t kNmiVector = 0xFFFA;
    static constexpr std::uint16_t kResetVector = 0xFFFC;
    static constexpr std::uint16_t kIrqVector = 0xFFFE;

    explicit Mos6502(Bus& bus, Mos6502Variant variant = Mos6502Variant::Nmos)
        : bus_(bus), variant_(variant), decimalSupported_(variant != Mos6502Variant::Ricoh2A03)
    {
        static_assert(Mos6502Bus<Bus>, "Bus needs read(uint16_t) -> uint8_t and write(uint16_t, uint8_t)");
    }

    // --- registers (public for systems, tests and the debugger) ------------------------
    std::uint16_t pc = 0;
    std::uint8_t a = 0;
    std::uint8_t x = 0;
    std::uint8_t y = 0;
    std::uint8_t s = 0xFD;
    std::uint8_t p = U | I;
    std::uint64_t cycles = 0; // bus cycles since construction

    // Power-on state followed by the reset sequence.
    void powerOn()
    {
        a = x = y = 0;
        s = 0;
        p = U | I;
        nmiLine_ = irqLine_ = false;
        clearInterruptState();
        reset();
    }

    // The reset sequence: 7 cycles, three suppressed stack pushes, then PC from $FFFC.
    // Registers other than S, P and PC keep their values (as on the real chip).
    void reset()
    {
        jammed_ = false;
        clearInterruptState();
        read(pc);
        read(pc);
        read(stackAddress(s--));
        read(stackAddress(s--));
        read(stackAddress(s--));
        p |= I;
        pc = readWord(kResetVector);
    }

    // Executes one instruction, or the interrupt sequence if an interrupt is pending.
    void step()
    {
        if (jammed_) {
            read(0xFFFF);
            return;
        }
        if (interruptPending_) {
            // The 6502 runs at least one instruction of the handler before the next interrupt.
            interruptPending_ = false;
            interrupt();
            return;
        }
        const std::uint8_t opcode = fetch();
        execute(opcode);
        // Like the IRQ/NMI sequence, BRK does not poll for interrupts at its end: a pending NMI
        // is taken after the first instruction of the handler.
        interruptPending_ = opcode != 0x00 && (prevNeedNmi_ || prevRunIrq_);
    }

    // Interrupt inputs, active high (the system inverts the active-low pins).
    // NMI is edge-triggered, IRQ is level-triggered.
    void setNmi(bool asserted) { nmiLine_ = asserted; }
    void setIrq(bool asserted) { irqLine_ = asserted; }

    // True once a JAM/KIL opcode has halted the CPU; only reset() recovers.
    bool jammed() const { return jammed_; }

    // True if the next step() runs an interrupt sequence instead of the instruction at pc.
    bool interruptPending() const { return interruptPending_; }

    bool decimalSupported() const { return decimalSupported_; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("mos6502");
        ar.io(self.pc);
        ar.io(self.a);
        ar.io(self.x);
        ar.io(self.y);
        ar.io(self.s);
        ar.io(self.p);
        ar.io(self.cycles);
        ar.io(self.nmiLine_);
        ar.io(self.irqLine_);
        ar.io(self.prevNmiLine_);
        ar.io(self.needNmi_);
        ar.io(self.prevNeedNmi_);
        ar.io(self.runIrq_);
        ar.io(self.prevRunIrq_);
        ar.io(self.interruptPending_);
        ar.io(self.jammed_);
    }

private:
    using Op = m6502::Op;
    using Mode = m6502::Mode;

    // --- bus cycles -------------------------------------------------------------------

    std::uint8_t read(std::uint16_t address)
    {
        const std::uint8_t value = bus_.read(address);
        endCycle();
        return value;
    }

    void write(std::uint16_t address, std::uint8_t value)
    {
        bus_.write(address, value);
        endCycle();
    }

    // Interrupt line sampling, at the end of each cycle (phase 2).
    void endCycle()
    {
        ++cycles;
        prevNeedNmi_ = needNmi_;
        if (nmiLine_ && !prevNmiLine_)
            needNmi_ = true;
        prevNmiLine_ = nmiLine_;
        prevRunIrq_ = runIrq_;
        runIrq_ = irqLine_ && !(p & I);
    }

    void clearInterruptState()
    {
        prevNmiLine_ = nmiLine_;
        needNmi_ = prevNeedNmi_ = false;
        runIrq_ = prevRunIrq_ = false;
        interruptPending_ = false;
    }

    std::uint8_t fetch() { return read(pc++); }

    std::uint16_t fetchWord()
    {
        const std::uint8_t lo = fetch();
        return static_cast<std::uint16_t>(lo | (fetch() << 8));
    }

    std::uint16_t readWord(std::uint16_t address)
    {
        const std::uint8_t lo = read(address);
        return static_cast<std::uint16_t>(lo | (read(static_cast<std::uint16_t>(address + 1)) << 8));
    }

    static std::uint16_t stackAddress(std::uint8_t sp) { return static_cast<std::uint16_t>(0x100 | sp); }
    void push(std::uint8_t value) { write(stackAddress(s--), value); }
    std::uint8_t pull() { return read(stackAddress(++s)); }

    // --- addressing --------------------------------------------------------------------

    // Effective address of a memory operand. `alwaysDummy`: stores and read-modify-write
    // instructions always spend the extra indexing cycle, loads only when a page is crossed.
    std::uint16_t address(Mode mode, bool alwaysDummy)
    {
        switch (mode) {
        case Mode::Zp: return fetch();
        case Mode::Zpx:
        case Mode::Zpy: {
            const std::uint8_t base = fetch();
            read(base);
            return static_cast<std::uint8_t>(base + (mode == Mode::Zpx ? x : y));
        }
        case Mode::Abs: return fetchWord();
        case Mode::Abx: return indexed(fetchWord(), x, alwaysDummy);
        case Mode::Aby: return indexed(fetchWord(), y, alwaysDummy);
        case Mode::Izx: {
            std::uint8_t ptr = fetch();
            read(ptr);
            ptr = static_cast<std::uint8_t>(ptr + x);
            const std::uint8_t lo = read(ptr);
            return static_cast<std::uint16_t>(lo | (read(static_cast<std::uint8_t>(ptr + 1)) << 8));
        }
        case Mode::Izy: {
            const std::uint8_t ptr = fetch();
            const std::uint8_t lo = read(ptr);
            const auto base = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint8_t>(ptr + 1)) << 8));
            return indexed(base, y, alwaysDummy);
        }
        default: return 0; // not a memory operand
        }
    }

    std::uint16_t indexed(std::uint16_t base, std::uint8_t index, bool alwaysDummy)
    {
        const auto target = static_cast<std::uint16_t>(base + index);
        if (alwaysDummy || ((base ^ target) & 0xFF00))
            read(static_cast<std::uint16_t>((base & 0xFF00) | (target & 0x00FF))); // high byte not yet fixed
        return target;
    }

    // --- flag helpers ------------------------------------------------------------------

    void setFlag(Flag flag, bool on) { p = on ? static_cast<std::uint8_t>(p | flag) : static_cast<std::uint8_t>(p & ~flag); }
    void setNZ(std::uint8_t value)
    {
        setFlag(Z, value == 0);
        setFlag(N, value & 0x80);
    }
    bool decimalActive() const { return decimalSupported_ && (p & D); }

    // --- ALU ---------------------------------------------------------------------------

    void adc(std::uint8_t m)
    {
        const int carry = p & C;
        if (!decimalActive()) {
            const int sum = a + m + carry;
            setFlag(V, ~(a ^ m) & (a ^ sum) & 0x80);
            setFlag(C, sum > 0xFF);
            a = static_cast<std::uint8_t>(sum);
            setNZ(a);
            return;
        }
        // NMOS decimal mode: Z comes from the binary sum, N and V from the intermediate
        // result before the high nibble is adjusted (Bruce Clark, "Decimal Mode" appendix A).
        int lo = (a & 0x0F) + (m & 0x0F) + carry;
        if (lo >= 0x0A)
            lo = ((lo + 0x06) & 0x0F) + 0x10;
        int result = (a & 0xF0) + (m & 0xF0) + lo;
        const int signedResult = static_cast<std::int8_t>(a & 0xF0) + static_cast<std::int8_t>(m & 0xF0) + lo;
        setFlag(Z, ((a + m + carry) & 0xFF) == 0);
        setFlag(N, signedResult & 0x80);
        setFlag(V, signedResult < -128 || signedResult > 127);
        if (result >= 0xA0)
            result += 0x60;
        setFlag(C, result >= 0x100);
        a = static_cast<std::uint8_t>(result);
    }

    void sbc(std::uint8_t m)
    {
        if (!decimalActive()) {
            adc(static_cast<std::uint8_t>(~m));
            return;
        }
        // NMOS decimal mode: all flags come from the binary subtraction.
        const int borrow = 1 - (p & C);
        const int diff = a - m - borrow;
        setFlag(C, diff >= 0);
        setFlag(V, (a ^ m) & (a ^ diff) & 0x80);
        setNZ(static_cast<std::uint8_t>(diff));
        int lo = (a & 0x0F) - (m & 0x0F) - borrow;
        if (lo < 0)
            lo = ((lo - 0x06) & 0x0F) - 0x10;
        int result = (a & 0xF0) - (m & 0xF0) + lo;
        if (result < 0)
            result -= 0x60;
        a = static_cast<std::uint8_t>(result);
    }

    void compare(std::uint8_t reg, std::uint8_t m)
    {
        setFlag(C, reg >= m);
        setNZ(static_cast<std::uint8_t>(reg - m));
    }

    std::uint8_t asl(std::uint8_t v)
    {
        setFlag(C, v & 0x80);
        v = static_cast<std::uint8_t>(v << 1);
        setNZ(v);
        return v;
    }
    std::uint8_t lsr(std::uint8_t v)
    {
        setFlag(C, v & 0x01);
        v = static_cast<std::uint8_t>(v >> 1);
        setNZ(v);
        return v;
    }
    std::uint8_t rol(std::uint8_t v)
    {
        const int carry = p & C;
        setFlag(C, v & 0x80);
        v = static_cast<std::uint8_t>((v << 1) | carry);
        setNZ(v);
        return v;
    }
    std::uint8_t ror(std::uint8_t v)
    {
        const int carry = p & C;
        setFlag(C, v & 0x01);
        v = static_cast<std::uint8_t>((v >> 1) | (carry << 7));
        setNZ(v);
        return v;
    }

    void arr(std::uint8_t m)
    {
        const std::uint8_t t = a & m;
        const int carry = p & C;
        a = static_cast<std::uint8_t>((t >> 1) | (carry << 7));
        if (!decimalActive()) {
            setNZ(a);
            setFlag(C, a & 0x40);
            setFlag(V, ((a >> 6) ^ (a >> 5)) & 1);
            return;
        }
        setFlag(N, carry);
        setFlag(Z, a == 0);
        setFlag(V, (t ^ a) & 0x40);
        if ((t & 0x0F) + (t & 0x01) > 0x05)
            a = static_cast<std::uint8_t>((a & 0xF0) | ((a + 0x06) & 0x0F));
        const bool highCarry = (t >> 4) + ((t >> 4) & 0x01) > 0x05;
        setFlag(C, highCarry);
        if (highCarry)
            a = static_cast<std::uint8_t>(a + 0x60);
    }

    // Loads and other instructions that only read their operand.
    void readOp(Op op, std::uint8_t m)
    {
        switch (op) {
        case Op::LDA: setNZ(a = m); break;
        case Op::LDX: setNZ(x = m); break;
        case Op::LDY: setNZ(y = m); break;
        case Op::LAX: setNZ(a = x = m); break;
        case Op::AND: setNZ(a &= m); break;
        case Op::ORA: setNZ(a |= m); break;
        case Op::EOR: setNZ(a ^= m); break;
        case Op::ADC: adc(m); break;
        case Op::SBC: sbc(m); break;
        case Op::CMP: compare(a, m); break;
        case Op::CPX: compare(x, m); break;
        case Op::CPY: compare(y, m); break;
        case Op::BIT:
            setFlag(Z, (a & m) == 0);
            setFlag(N, m & 0x80);
            setFlag(V, m & 0x40);
            break;
        case Op::NOP: break;
        case Op::ANC:
            setNZ(a &= m);
            setFlag(C, a & 0x80);
            break;
        case Op::ALR: a = lsr(a & m); break;
        case Op::ARR: arr(m); break;
        case Op::SBX: {
            const std::uint8_t t = a & x;
            setFlag(C, t >= m);
            setNZ(x = static_cast<std::uint8_t>(t - m));
            break;
        }
        case Op::LAS: setNZ(a = x = s = (m & s)); break;
        // Unstable: the result depends on the chip and even its temperature. 0xEE is the
        // "magic constant" SingleStepTests assume; for LXA on the 2A03, blargg's tests (checked
        // on real consoles) expect 0xFF, i.e. A = X = operand.
        case Op::ANE: setNZ(a = static_cast<std::uint8_t>((a | 0xEE) & x & m)); break;
        case Op::LXA: setNZ(a = x = static_cast<std::uint8_t>((a | (variant_ == Mos6502Variant::Ricoh2A03 ? 0xFF : 0xEE)) & m)); break;
        default: break;
        }
    }

    // Read-modify-write instructions, including the undocumented combined ones.
    std::uint8_t modifyOp(Op op, std::uint8_t v)
    {
        switch (op) {
        case Op::ASL: return asl(v);
        case Op::LSR: return lsr(v);
        case Op::ROL: return rol(v);
        case Op::ROR: return ror(v);
        case Op::INC: v = static_cast<std::uint8_t>(v + 1); setNZ(v); return v;
        case Op::DEC: v = static_cast<std::uint8_t>(v - 1); setNZ(v); return v;
        case Op::SLO: v = asl(v); setNZ(a |= v); return v;
        case Op::RLA: v = rol(v); setNZ(a &= v); return v;
        case Op::SRE: v = lsr(v); setNZ(a ^= v); return v;
        case Op::RRA: v = ror(v); adc(v); return v;
        case Op::DCP: v = static_cast<std::uint8_t>(v - 1); compare(a, v); return v;
        case Op::ISC: v = static_cast<std::uint8_t>(v + 1); sbc(v); return v;
        default: return v;
        }
    }

    static bool isModify(Op op)
    {
        switch (op) {
        case Op::ASL: case Op::LSR: case Op::ROL: case Op::ROR: case Op::INC: case Op::DEC:
        case Op::SLO: case Op::RLA: case Op::SRE: case Op::RRA: case Op::DCP: case Op::ISC:
            return true;
        default:
            return false;
        }
    }

    // SHA / SHX / SHY / TAS store `value & (high byte of the base address + 1)`; when the
    // indexing crosses a page, that value also replaces the high byte of the address.
    void unstableStore(Mode mode, std::uint8_t index, std::uint8_t value)
    {
        std::uint16_t base;
        if (mode == Mode::Izy) {
            const std::uint8_t ptr = fetch();
            const std::uint8_t lo = read(ptr);
            base = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint8_t>(ptr + 1)) << 8));
        } else {
            base = fetchWord();
        }
        auto target = static_cast<std::uint16_t>(base + index);
        read(static_cast<std::uint16_t>((base & 0xFF00) | (target & 0x00FF)));
        const auto stored = static_cast<std::uint8_t>(value & ((base >> 8) + 1));
        if ((base ^ target) & 0xFF00)
            target = static_cast<std::uint16_t>((stored << 8) | (target & 0x00FF));
        write(target, stored);
    }

    // --- control flow ------------------------------------------------------------------

    void branch(bool taken)
    {
        const auto offset = static_cast<std::int8_t>(fetch());
        if (!taken)
            return;
        // A taken branch that does not cross a page does not poll interrupts on its last
        // cycle, so an IRQ that arrives then waits one more instruction.
        if (runIrq_ && !prevRunIrq_)
            runIrq_ = false;
        read(pc);
        const auto target = static_cast<std::uint16_t>(pc + offset);
        if ((target ^ pc) & 0xFF00)
            read(static_cast<std::uint16_t>((pc & 0xFF00) | (target & 0x00FF)));
        pc = target;
    }

    // IRQ / NMI sequence (BRK shares the tail). An NMI that arrives before the vector is
    // fetched takes over the sequence ("hijacking").
    void interrupt()
    {
        read(pc);
        read(pc);
        pushVectorTail(false);
    }

    void pushVectorTail(bool brk)
    {
        push(static_cast<std::uint8_t>(pc >> 8));
        push(static_cast<std::uint8_t>(pc));
        const bool nmi = needNmi_;
        push(static_cast<std::uint8_t>(p | U | (brk ? B : 0)));
        p |= I;
        if (nmi)
            needNmi_ = false;
        pc = readWord(nmi ? kNmiVector : kIrqVector);
    }

    // --- dispatch ----------------------------------------------------------------------

    void execute(std::uint8_t opcode)
    {
        const m6502::Opcode info = m6502::kOpcodes[opcode];
        const Op op = info.op;
        const Mode mode = info.mode;

        switch (op) {
        // control flow
        case Op::BRK:
            fetch(); // padding byte
            pushVectorTail(true);
            return;
        case Op::JSR: {
            const std::uint8_t lo = fetch();
            read(stackAddress(s));
            push(static_cast<std::uint8_t>(pc >> 8));
            push(static_cast<std::uint8_t>(pc));
            pc = static_cast<std::uint16_t>(lo | (read(pc) << 8));
            return;
        }
        case Op::RTS:
            read(pc);
            read(stackAddress(s));
            pc = pull();
            pc = static_cast<std::uint16_t>(pc | (pull() << 8));
            read(pc++);
            return;
        case Op::RTI:
            read(pc);
            read(stackAddress(s));
            p = static_cast<std::uint8_t>((pull() & ~B) | U);
            pc = pull();
            pc = static_cast<std::uint16_t>(pc | (pull() << 8));
            return;
        case Op::JMP:
            if (mode == Mode::Abs) {
                pc = fetchWord();
            } else {
                // JMP ($xxFF) reads the high byte from $xx00: the carry does not propagate.
                const std::uint16_t ptr = fetchWord();
                const std::uint8_t lo = read(ptr);
                pc = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint16_t>((ptr & 0xFF00) | ((ptr + 1) & 0x00FF))) << 8));
            }
            return;
        case Op::BPL: branch(!(p & N)); return;
        case Op::BMI: branch(p & N); return;
        case Op::BVC: branch(!(p & V)); return;
        case Op::BVS: branch(p & V); return;
        case Op::BCC: branch(!(p & C)); return;
        case Op::BCS: branch(p & C); return;
        case Op::BNE: branch(!(p & Z)); return;
        case Op::BEQ: branch(p & Z); return;

        // stack
        case Op::PHA: read(pc); push(a); return;
        case Op::PHP: read(pc); push(static_cast<std::uint8_t>(p | B | U)); return;
        case Op::PLA: read(pc); read(stackAddress(s)); setNZ(a = pull()); return;
        case Op::PLP:
            read(pc);
            read(stackAddress(s));
            p = static_cast<std::uint8_t>((pull() & ~B) | U);
            return;

        // stores
        case Op::STA: write(address(mode, true), a); return;
        case Op::STX: write(address(mode, true), x); return;
        case Op::STY: write(address(mode, true), y); return;
        case Op::SAX: write(address(mode, true), a & x); return;
        case Op::SHA: unstableStore(mode, y, a & x); return;
        case Op::SHX: unstableStore(mode, y, x); return;
        case Op::SHY: unstableStore(mode, x, y); return;
        case Op::TAS:
            s = a & x;
            unstableStore(mode, y, s);
            return;

        case Op::JAM:
            // The CPU locks up; the bus keeps seeing reads of $FFFF / $FFFE.
            read(pc);
            read(0xFFFF);
            read(0xFFFE);
            read(0xFFFE);
            jammed_ = true;
            return;

        default: break;
        }

        if (mode == Mode::Imp || mode == Mode::Acc) {
            read(pc); // every one-byte instruction reads the next byte and discards it
            switch (op) {
            case Op::CLC: p &= ~C; break;
            case Op::SEC: p |= C; break;
            case Op::CLI: p &= ~I; break;
            case Op::SEI: p |= I; break;
            case Op::CLD: p &= ~D; break;
            case Op::SED: p |= D; break;
            case Op::CLV: p &= ~V; break;
            case Op::TAX: setNZ(x = a); break;
            case Op::TAY: setNZ(y = a); break;
            case Op::TXA: setNZ(a = x); break;
            case Op::TYA: setNZ(a = y); break;
            case Op::TSX: setNZ(x = s); break;
            case Op::TXS: s = x; break;
            case Op::INX: setNZ(++x); break;
            case Op::INY: setNZ(++y); break;
            case Op::DEX: setNZ(--x); break;
            case Op::DEY: setNZ(--y); break;
            case Op::NOP: break;
            default: a = modifyOp(op, a); break; // ASL A, LSR A, ROL A, ROR A
            }
            return;
        }

        if (mode == Mode::Imm) {
            readOp(op, fetch());
            return;
        }

        if (isModify(op)) {
            // Read, write the unmodified value back (one dummy write), write the result.
            const std::uint16_t ea = address(mode, true);
            std::uint8_t v = read(ea);
            write(ea, v);
            v = modifyOp(op, v);
            write(ea, v);
            return;
        }

        readOp(op, read(address(mode, false)));
    }

    Bus& bus_;
    Mos6502Variant variant_;
    bool decimalSupported_;

    bool nmiLine_ = false;
    bool irqLine_ = false;
    bool prevNmiLine_ = false;
    bool needNmi_ = false;     // NMI edge seen, not yet serviced
    bool prevNeedNmi_ = false; // ... as of the end of the previous cycle
    bool runIrq_ = false;      // IRQ asserted and not masked at the end of this cycle
    bool prevRunIrq_ = false;  // ... at the end of the previous cycle
    bool interruptPending_ = false;
    bool jammed_ = false;
};

} // namespace emu::cpu
