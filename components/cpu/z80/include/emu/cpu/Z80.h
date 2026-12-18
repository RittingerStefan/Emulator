#pragma once

// Zilog Z80 core (NMOS), shared by every Z80-based system (Sega Master System, Game Gear, and
// later ZX Spectrum, MSX, ColecoVision ...). Like the 6502 core it is a template over the
// system's bus so that memory accesses inline.
//
// Timing model: `cycles` counts T-states. Every memory or I/O access happens at the T-state
// where the real chip asserts /RD or /WR, so a system that looks at `cycles` inside a bus call
// knows exactly when the access happens (the SMS VDP needs this to answer V counter reads and
// status reads correctly):
//
//     opcode fetch (M1)   4 T, read at T2      memory read / write  3 T, access at T2
//     I/O read / write    4 T, access at T3    internal cycles      counted where they occur
//
// Everything the documentation calls "undocumented" is implemented, because games and test
// programs rely on it: the X/Y flags (bits 3 and 5), MEMPTR (`wz`, visible through BIT n,(HL)),
// the Q register (visible through SCF/CCF), the IXH/IXL/IYH/IYL halves, the DDCB/FDCB forms that
// also store into a register, SLL, OUT (C),0, the duplicate NEG/RETN/IM opcodes, the
// LD A,I / LD A,R parity quirk and the flags of interrupted block instructions.
//
// Validated against ZEXDOC / ZEXALL and the SingleStepTests suite (registers, memory, I/O and
// the T-state of every access); see tests/components/cpuz80/.

#include <array>
#include <concepts>
#include <cstdint>

namespace emu::cpu {

template <class T>
concept Z80Bus = requires(T& bus, std::uint16_t address, std::uint8_t value) {
    { bus.read(address) } -> std::convertible_to<std::uint8_t>;
    bus.write(address, value);
    { bus.in(address) } -> std::convertible_to<std::uint8_t>;
    bus.out(address, value);
};

namespace z80 {

// Flag lookup tables: S, Z, X, Y (and P/V for the parity variant) of an 8-bit result.
struct FlagTables {
    std::array<std::uint8_t, 256> sz53{};
    std::array<std::uint8_t, 256> sz53p{};

    constexpr FlagTables()
    {
        for (int i = 0; i < 256; ++i) {
            const auto v = static_cast<std::uint8_t>(i);
            sz53[i] = static_cast<std::uint8_t>((v & 0xA8) | (v == 0 ? 0x40 : 0));
            int bits = 0;
            for (int b = 0; b < 8; ++b)
                bits += (v >> b) & 1;
            sz53p[i] = static_cast<std::uint8_t>(sz53[i] | ((bits & 1) ? 0 : 0x04));
        }
    }
};

inline constexpr FlagTables kFlagTables{};

} // namespace z80

// Not constrained with Z80Bus directly so that a bus can name Z80<Bus> while still
// incomplete; the constructor checks it.
template <class Bus>
class Z80 {
public:
    enum Flag : std::uint8_t {
        C = 0x01,  // carry
        N = 0x02,  // add / subtract (for DAA)
        PV = 0x04, // parity / overflow
        X = 0x08,  // undocumented: copy of bit 3 of some result
        H = 0x10,  // half carry
        Y = 0x20,  // undocumented: copy of bit 5 of some result
        Z = 0x40,  // zero
        S = 0x80,  // sign
    };

    explicit Z80(Bus& bus) : bus_(bus)
    {
        static_assert(Z80Bus<Bus>, "Bus needs read/write(uint16_t[, uint8_t]) and in/out(uint16_t[, uint8_t])");
    }

    // --- registers (public for systems, tests and the debugger) ------------------------
    std::uint8_t a = 0xFF;
    std::uint8_t f = 0xFF;
    std::uint16_t bc = 0xFFFF, de = 0xFFFF, hl = 0xFFFF;
    std::uint16_t af2 = 0xFFFF, bc2 = 0xFFFF, de2 = 0xFFFF, hl2 = 0xFFFF; // shadow set
    std::uint16_t ix = 0xFFFF, iy = 0xFFFF;
    std::uint16_t sp = 0xFFFF;
    std::uint16_t pc = 0;
    std::uint16_t wz = 0; // MEMPTR, an internal register that leaks into the X/Y flags
    std::uint8_t i = 0;
    std::uint8_t r = 0;
    std::uint8_t im = 0; // interrupt mode 0, 1 or 2
    bool iff1 = false;
    bool iff2 = false;
    std::uint8_t q = 0;       // F if the last instruction wrote the flags, else 0 (SCF/CCF use it)
    bool afterEi = false;     // the last instruction was EI: interrupts wait one more instruction
    bool afterLdAir = false;  // the last instruction was LD A,I / LD A,R
    bool halted = false;
    std::uint64_t cycles = 0; // T-states since construction

    // Power-on: AF and SP read as $FFFF on real chips, the rest is undefined.
    void powerOn()
    {
        a = f = 0xFF;
        bc = de = hl = ix = iy = sp = 0xFFFF;
        af2 = bc2 = de2 = hl2 = 0xFFFF;
        reset();
    }

    // The /RESET input: clears PC, I, R, the interrupt state and the mode; other registers keep
    // their values.
    void reset()
    {
        pc = 0;
        i = r = 0;
        im = 0;
        iff1 = iff2 = false;
        wz = 0;
        q = 0;
        afterEi = afterLdAir = false;
        halted = false;
        nmiPending_ = false;
    }

    // Interrupt inputs, active high (the system inverts the active-low pins).
    // NMI is edge-triggered, INT is level-triggered.
    void setNmi(bool asserted)
    {
        if (asserted && !nmiLine_)
            nmiPending_ = true;
        nmiLine_ = asserted;
    }
    void setInt(bool asserted) { intLine_ = asserted; }

    // Value the interrupting device puts on the data bus in modes 0 and 2. The SMS leaves the
    // bus floating ($FF, which mode 0 executes as RST $38).
    std::uint8_t interruptData = 0xFF;

    // True if the next step() runs an interrupt sequence instead of an instruction.
    bool interruptPending() const { return nmiPending_ || (intLine_ && iff1 && !afterEi); }

    // Executes one instruction (prefixes included), one HALT cycle, or an interrupt sequence.
    void step()
    {
        if (nmiPending_) {
            nmiPending_ = false;
            acceptNmi();
            return;
        }
        if (intLine_ && iff1 && !afterEi) {
            acceptInt();
            return;
        }
        afterEi = false;
        afterLdAir = false;
        flagsWritten_ = false;
        if (halted) {
            // The CPU keeps running M1 cycles (NOPs) without advancing PC.
            cycles += 4;
            incrementR();
        } else {
            execute();
        }
        q = flagsWritten_ ? f : 0;
    }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("z80");
        ar.io(self.a);
        ar.io(self.f);
        ar.io(self.bc);
        ar.io(self.de);
        ar.io(self.hl);
        ar.io(self.af2);
        ar.io(self.bc2);
        ar.io(self.de2);
        ar.io(self.hl2);
        ar.io(self.ix);
        ar.io(self.iy);
        ar.io(self.sp);
        ar.io(self.pc);
        ar.io(self.wz);
        ar.io(self.i);
        ar.io(self.r);
        ar.io(self.im);
        ar.io(self.iff1);
        ar.io(self.iff2);
        ar.io(self.q);
        ar.io(self.afterEi);
        ar.io(self.afterLdAir);
        ar.io(self.halted);
        ar.io(self.cycles);
        ar.io(self.interruptData);
        ar.io(self.nmiLine_);
        ar.io(self.nmiPending_);
        ar.io(self.intLine_);
    }

private:
    static constexpr const auto& kSz53 = z80::kFlagTables.sz53;
    static constexpr const auto& kSz53p = z80::kFlagTables.sz53p;

    // --- bus cycles -------------------------------------------------------------------

    void incrementR() { r = static_cast<std::uint8_t>((r & 0x80) | ((r + 1) & 0x7F)); }

    std::uint8_t fetchOpcode()
    {
        cycles += 1;
        const std::uint8_t value = bus_.read(pc++);
        cycles += 3;
        incrementR();
        return value;
    }

    std::uint8_t read(std::uint16_t address)
    {
        cycles += 1;
        const std::uint8_t value = bus_.read(address);
        cycles += 2;
        return value;
    }

    void write(std::uint16_t address, std::uint8_t value)
    {
        cycles += 1;
        bus_.write(address, value);
        cycles += 2;
    }

    std::uint8_t input(std::uint16_t port)
    {
        cycles += 2;
        const std::uint8_t value = bus_.in(port);
        cycles += 2;
        return value;
    }

    void output(std::uint16_t port, std::uint8_t value)
    {
        cycles += 2;
        bus_.out(port, value);
        cycles += 2;
    }

    void tick(int n) { cycles += static_cast<std::uint64_t>(n); }

    std::uint8_t fetchByte() { return read(pc++); }

    std::uint16_t fetchWord()
    {
        const std::uint8_t lo = fetchByte();
        return static_cast<std::uint16_t>(lo | (fetchByte() << 8));
    }

    void push(std::uint16_t value)
    {
        write(--sp, static_cast<std::uint8_t>(value >> 8));
        write(--sp, static_cast<std::uint8_t>(value));
    }

    std::uint16_t pop()
    {
        const std::uint8_t lo = read(sp++);
        return static_cast<std::uint16_t>(lo | (read(sp++) << 8));
    }

    void setFlags(std::uint8_t value)
    {
        f = value;
        flagsWritten_ = true;
    }

    // --- interrupts -------------------------------------------------------------------

    void leaveHalt() { halted = false; }

    void acceptNmi()
    {
        leaveHalt();
        if (afterLdAir)
            f &= static_cast<std::uint8_t>(~PV);
        afterEi = afterLdAir = false;
        q = 0;
        iff1 = false;
        incrementR();
        cycles += 5; // M1 cycle whose opcode is ignored
        push(pc);
        pc = 0x0066;
        wz = pc;
    }

    void acceptInt()
    {
        leaveHalt();
        if (afterLdAir)
            f &= static_cast<std::uint8_t>(~PV); // NMOS quirk: LD A,I / LD A,R report IFF2 = 0
        afterEi = afterLdAir = false;
        q = 0;
        iff1 = iff2 = false;
        incrementR();
        switch (im) {
        case 2: {
            cycles += 7; // acknowledge cycle with two wait states, plus one internal cycle
            push(pc);
            const auto vector = static_cast<std::uint16_t>((i << 8) | interruptData);
            const std::uint8_t lo = read(vector);
            pc = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint16_t>(vector + 1)) << 8));
            break;
        }
        case 1:
            cycles += 7;
            push(pc);
            pc = 0x0038;
            break;
        default:
            // Mode 0 executes the instruction on the data bus; only RST is supported (it is what
            // every Z80 system with interrupt hardware puts there). Anything else acts as RST $38.
            cycles += 7;
            push(pc);
            pc = (interruptData & 0xC7) == 0xC7 ? static_cast<std::uint16_t>(interruptData & 0x38) : 0x0038;
            break;
        }
        wz = pc;
    }

    // --- registers by opcode field ------------------------------------------------------

    // r[] in opcode tables: B C D E H L (HL) A. H and L become IXH/IXL (IYH/IYL) after a
    // DD (FD) prefix, except in instructions that also use (IX+d).
    std::uint8_t reg(int index) const
    {
        switch (index) {
        case 0: return static_cast<std::uint8_t>(bc >> 8);
        case 1: return static_cast<std::uint8_t>(bc);
        case 2: return static_cast<std::uint8_t>(de >> 8);
        case 3: return static_cast<std::uint8_t>(de);
        case 4: return static_cast<std::uint8_t>(*xy_ >> 8);
        case 5: return static_cast<std::uint8_t>(*xy_);
        default: return a;
        }
    }

    void setReg(int index, std::uint8_t value)
    {
        switch (index) {
        case 0: bc = static_cast<std::uint16_t>((bc & 0x00FF) | (value << 8)); break;
        case 1: bc = static_cast<std::uint16_t>((bc & 0xFF00) | value); break;
        case 2: de = static_cast<std::uint16_t>((de & 0x00FF) | (value << 8)); break;
        case 3: de = static_cast<std::uint16_t>((de & 0xFF00) | value); break;
        case 4: *xy_ = static_cast<std::uint16_t>((*xy_ & 0x00FF) | (value << 8)); break;
        case 5: *xy_ = static_cast<std::uint16_t>((*xy_ & 0xFF00) | value); break;
        default: a = value; break;
        }
    }

    // r[] without the IX/IY substitution.
    std::uint8_t regPlain(int index)
    {
        std::uint16_t* saved = xy_;
        xy_ = &hl;
        const std::uint8_t value = reg(index);
        xy_ = saved;
        return value;
    }

    void setRegPlain(int index, std::uint8_t value)
    {
        std::uint16_t* saved = xy_;
        xy_ = &hl;
        setReg(index, value);
        xy_ = saved;
    }

    // rp[]: BC DE HL SP (HL = IX/IY after a prefix).
    std::uint16_t& pair(int index)
    {
        switch (index) {
        case 0: return bc;
        case 1: return de;
        case 2: return *xy_;
        default: return sp;
        }
    }

    // Address of an (HL) operand: HL, or IX+d / IY+d after a prefix (reads d, then spends
    // `internal` T-states adding it).
    std::uint16_t operandAddress(int internal)
    {
        if (!indexed_)
            return hl;
        const auto d = static_cast<std::int8_t>(fetchByte());
        tick(internal);
        wz = static_cast<std::uint16_t>(*xy_ + d);
        return wz;
    }

    bool condition(int index) const
    {
        switch (index) {
        case 0: return !(f & Z);
        case 1: return f & Z;
        case 2: return !(f & C);
        case 3: return f & C;
        case 4: return !(f & PV);
        case 5: return f & PV;
        case 6: return !(f & S);
        default: return f & S;
        }
    }

    // --- arithmetic -------------------------------------------------------------------

    void add8(std::uint8_t value, int carry)
    {
        const unsigned result = a + value + static_cast<unsigned>(carry);
        const auto r8 = static_cast<std::uint8_t>(result);
        setFlags(static_cast<std::uint8_t>(kSz53[r8] | ((a ^ value ^ r8) & H) |
                                           (((a ^ ~value) & (a ^ r8) & 0x80) ? PV : 0) | ((result >> 8) & C)));
        a = r8;
    }

    // SUB / SBC / CP. CP takes X and Y from the operand instead of the result.
    void sub8(std::uint8_t value, int carry, bool store)
    {
        const unsigned result = static_cast<unsigned>(a) - value - static_cast<unsigned>(carry);
        const auto r8 = static_cast<std::uint8_t>(result);
        const std::uint8_t xy = store ? r8 : value;
        setFlags(static_cast<std::uint8_t>((r8 & S) | (r8 == 0 ? Z : 0) | (xy & (X | Y)) | ((a ^ value ^ r8) & H) |
                                           (((a ^ value) & (a ^ r8) & 0x80) ? PV : 0) | N | ((result >> 8) & C)));
        if (store)
            a = r8;
    }

    void alu(int operation, std::uint8_t value)
    {
        switch (operation) {
        case 0: add8(value, 0); break;
        case 1: add8(value, f & C); break;
        case 2: sub8(value, 0, true); break;
        case 3: sub8(value, f & C, true); break;
        case 4:
            a &= value;
            setFlags(static_cast<std::uint8_t>(kSz53p[a] | H));
            break;
        case 5:
            a ^= value;
            setFlags(kSz53p[a]);
            break;
        case 6:
            a |= value;
            setFlags(kSz53p[a]);
            break;
        default: sub8(value, 0, false); break;
        }
    }

    std::uint8_t inc8(std::uint8_t value)
    {
        const auto result = static_cast<std::uint8_t>(value + 1);
        setFlags(static_cast<std::uint8_t>((f & C) | kSz53[result] | ((value & 0x0F) == 0x0F ? H : 0) |
                                           (value == 0x7F ? PV : 0)));
        return result;
    }

    std::uint8_t dec8(std::uint8_t value)
    {
        const auto result = static_cast<std::uint8_t>(value - 1);
        setFlags(static_cast<std::uint8_t>((f & C) | N | kSz53[result] | ((value & 0x0F) == 0 ? H : 0) |
                                           (value == 0x80 ? PV : 0)));
        return result;
    }

    std::uint16_t add16(std::uint16_t x, std::uint16_t y)
    {
        const std::uint32_t result = static_cast<std::uint32_t>(x) + y;
        wz = static_cast<std::uint16_t>(x + 1);
        setFlags(static_cast<std::uint8_t>((f & (S | Z | PV)) | ((result >> 8) & (X | Y)) |
                                           (((x ^ y ^ result) >> 8) & H) | ((result >> 16) & C)));
        tick(7);
        return static_cast<std::uint16_t>(result);
    }

    void adc16(std::uint16_t value)
    {
        const std::uint32_t result = static_cast<std::uint32_t>(hl) + value + (f & C);
        wz = static_cast<std::uint16_t>(hl + 1);
        setFlags(static_cast<std::uint8_t>(((result >> 8) & (S | X | Y)) | ((result & 0xFFFF) == 0 ? Z : 0) |
                                           (((hl ^ value ^ result) >> 8) & H) |
                                           ((~(hl ^ value) & (hl ^ result) & 0x8000) ? PV : 0) | ((result >> 16) & C)));
        hl = static_cast<std::uint16_t>(result);
        tick(7);
    }

    void sbc16(std::uint16_t value)
    {
        const std::uint32_t result = static_cast<std::uint32_t>(hl) - value - (f & C);
        wz = static_cast<std::uint16_t>(hl + 1);
        setFlags(static_cast<std::uint8_t>(((result >> 8) & (S | X | Y)) | ((result & 0xFFFF) == 0 ? Z : 0) |
                                           (((hl ^ value ^ result) >> 8) & H) |
                                           (((hl ^ value) & (hl ^ result) & 0x8000) ? PV : 0) | N |
                                           ((result >> 16) & C)));
        hl = static_cast<std::uint16_t>(result);
        tick(7);
    }

    void daa()
    {
        std::uint8_t diff = 0;
        std::uint8_t carry = f & C;
        if ((f & H) || (a & 0x0F) > 9)
            diff = 0x06;
        if (carry || a > 0x99) {
            diff |= 0x60;
            carry = C;
        }
        std::uint8_t half = 0;
        if (f & N)
            half = ((f & H) && (a & 0x0F) < 6) ? H : 0;
        else
            half = (a & 0x0F) > 9 ? H : 0;
        a = static_cast<std::uint8_t>((f & N) ? a - diff : a + diff);
        setFlags(static_cast<std::uint8_t>(kSz53p[a] | (f & N) | carry | half));
    }

    // CB-prefixed rotates and shifts: RLC RRC RL RR SLA SRA SLL SRL.
    std::uint8_t rotate(int operation, std::uint8_t value)
    {
        std::uint8_t result = 0;
        std::uint8_t carry = 0;
        switch (operation) {
        case 0: carry = value >> 7; result = static_cast<std::uint8_t>((value << 1) | carry); break;
        case 1: carry = value & 1; result = static_cast<std::uint8_t>((value >> 1) | (carry << 7)); break;
        case 2: carry = value >> 7; result = static_cast<std::uint8_t>((value << 1) | (f & C)); break;
        case 3: carry = value & 1; result = static_cast<std::uint8_t>((value >> 1) | ((f & C) << 7)); break;
        case 4: carry = value >> 7; result = static_cast<std::uint8_t>(value << 1); break;
        case 5: carry = value & 1; result = static_cast<std::uint8_t>((value >> 1) | (value & 0x80)); break;
        case 6: carry = value >> 7; result = static_cast<std::uint8_t>((value << 1) | 1); break;
        default: carry = value & 1; result = static_cast<std::uint8_t>(value >> 1); break;
        }
        setFlags(static_cast<std::uint8_t>(kSz53p[result] | carry));
        return result;
    }

    // BIT n: X and Y come from `xySource` (the operand for registers, MEMPTR's high byte for
    // (HL), the address's high byte for (IX+d)).
    void bit(int n, std::uint8_t value, std::uint8_t xySource)
    {
        std::uint8_t flags = static_cast<std::uint8_t>((f & C) | H | (xySource & (X | Y)));
        if (!(value & (1u << n)))
            flags |= Z | PV;
        else if (n == 7)
            flags |= S;
        setFlags(flags);
    }

    // CB op applied to `value`; returns the new value (unused for BIT).
    std::uint8_t cbOperation(std::uint8_t op, std::uint8_t value, std::uint8_t xySource)
    {
        const int y = (op >> 3) & 7;
        switch (op >> 6) {
        case 0: return rotate(y, value);
        case 1: bit(y, value, xySource); return value;
        case 2: return static_cast<std::uint8_t>(value & ~(1u << y));
        default: return static_cast<std::uint8_t>(value | (1u << y));
        }
    }

    // --- instruction decoding ---------------------------------------------------------
    // Uses the x/y/z/p/q fields of the opcode (x = bits 7-6, y = 5-3, z = 2-0, p = y >> 1,
    // q = y & 1), see "Decoding Z80 opcodes" by Cristian Dinu.

    void execute()
    {
        std::uint8_t op = fetchOpcode();
        xy_ = &hl;
        indexed_ = false;
        while (op == 0xDD || op == 0xFD) {
            // To the flag logic a prefix is an instruction of its own that leaves F alone, so
            // SCF / CCF after DD / FD see Q = 0.
            xy_ = op == 0xDD ? &ix : &iy;
            indexed_ = true;
            q = 0;
            op = fetchOpcode();
        }
        if (op == 0xCB) {
            executeCb();
            return;
        }
        if (op == 0xED) {
            xy_ = &hl;
            indexed_ = false;
            executeEd(fetchOpcode());
            return;
        }

        const int x = op >> 6;
        const int y = (op >> 3) & 7;
        const int z = op & 7;
        const int p = y >> 1;
        const bool qBit = y & 1;

        switch (x) {
        case 0:
            switch (z) {
            case 0:
                switch (y) {
                case 0: break; // NOP
                case 1: {      // EX AF,AF'
                    const auto af = static_cast<std::uint16_t>((a << 8) | f);
                    a = static_cast<std::uint8_t>(af2 >> 8);
                    f = static_cast<std::uint8_t>(af2);
                    af2 = af;
                    break;
                }
                case 2: { // DJNZ e
                    tick(1);
                    const auto e = static_cast<std::int8_t>(fetchByte());
                    bc = static_cast<std::uint16_t>(bc - 0x100);
                    if (bc >> 8) {
                        tick(5);
                        pc = static_cast<std::uint16_t>(pc + e);
                        wz = pc;
                    }
                    break;
                }
                case 3: { // JR e
                    const auto e = static_cast<std::int8_t>(fetchByte());
                    tick(5);
                    pc = static_cast<std::uint16_t>(pc + e);
                    wz = pc;
                    break;
                }
                default: { // JR cc,e
                    const auto e = static_cast<std::int8_t>(fetchByte());
                    if (condition(y - 4)) {
                        tick(5);
                        pc = static_cast<std::uint16_t>(pc + e);
                        wz = pc;
                    }
                    break;
                }
                }
                break;
            case 1:
                if (!qBit)
                    pair(p) = fetchWord(); // LD rp,nn
                else
                    *xy_ = add16(*xy_, pair(p)); // ADD HL,rp
                break;
            case 2: executeIndirectLoad(p, qBit); break;
            case 3: // INC rp / DEC rp
                tick(2);
                pair(p) = static_cast<std::uint16_t>(pair(p) + (qBit ? -1 : 1));
                break;
            case 4:
            case 5:
                if (y == 6) { // INC (HL) / DEC (HL)
                    const std::uint16_t address = operandAddress(5);
                    const std::uint8_t value = read(address);
                    tick(1);
                    write(address, z == 4 ? inc8(value) : dec8(value));
                } else {
                    setReg(y, z == 4 ? inc8(reg(y)) : dec8(reg(y)));
                }
                break;
            case 6: // LD r,n
                if (y == 6) {
                    std::uint16_t address = hl;
                    std::uint8_t value = 0;
                    if (indexed_) {
                        const auto d = static_cast<std::int8_t>(fetchByte());
                        value = fetchByte();
                        tick(2);
                        address = wz = static_cast<std::uint16_t>(*xy_ + d);
                    } else {
                        value = fetchByte();
                    }
                    write(address, value);
                } else {
                    setReg(y, fetchByte());
                }
                break;
            default: executeAccumulatorOp(y); break;
            }
            break;

        case 1:
            if (y == 6 && z == 6) { // HALT
                halted = true;
            } else if (z == 6) {
                const std::uint16_t address = operandAddress(5);
                setRegPlain(y, read(address));
            } else if (y == 6) {
                const std::uint16_t address = operandAddress(5);
                write(address, regPlain(z));
            } else {
                setReg(y, reg(z));
            }
            break;

        case 2:
            if (z == 6) {
                const std::uint16_t address = operandAddress(5);
                alu(y, read(address));
            } else {
                alu(y, reg(z));
            }
            break;

        default: executeX3(y, z, p, qBit); break;
        }
    }

    // LD (BC),A  LD (DE),A  LD (nn),HL  LD (nn),A  and the loads in the other direction.
    void executeIndirectLoad(int p, bool load)
    {
        switch (p) {
        case 0:
        case 1: {
            const std::uint16_t address = p == 0 ? bc : de;
            if (load) {
                a = read(address);
                wz = static_cast<std::uint16_t>(address + 1);
            } else {
                write(address, a);
                wz = static_cast<std::uint16_t>(((address + 1) & 0xFF) | (a << 8));
            }
            break;
        }
        case 2: {
            const std::uint16_t address = fetchWord();
            if (load) {
                const std::uint8_t lo = read(address);
                *xy_ = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint16_t>(address + 1)) << 8));
            } else {
                write(address, static_cast<std::uint8_t>(*xy_));
                write(static_cast<std::uint16_t>(address + 1), static_cast<std::uint8_t>(*xy_ >> 8));
            }
            wz = static_cast<std::uint16_t>(address + 1);
            break;
        }
        default: {
            const std::uint16_t address = fetchWord();
            if (load) {
                a = read(address);
                wz = static_cast<std::uint16_t>(address + 1);
            } else {
                write(address, a);
                wz = static_cast<std::uint16_t>(((address + 1) & 0xFF) | (a << 8));
            }
            break;
        }
        }
    }

    // RLCA RRCA RLA RRA DAA CPL SCF CCF
    void executeAccumulatorOp(int y)
    {
        const auto keep = static_cast<std::uint8_t>(f & (S | Z | PV));
        switch (y) {
        case 0:
            a = static_cast<std::uint8_t>((a << 1) | (a >> 7));
            setFlags(static_cast<std::uint8_t>(keep | (a & (X | Y | C))));
            break;
        case 1: {
            const std::uint8_t carry = a & 1;
            a = static_cast<std::uint8_t>((a >> 1) | (carry << 7));
            setFlags(static_cast<std::uint8_t>(keep | (a & (X | Y)) | carry));
            break;
        }
        case 2: {
            const std::uint8_t carry = a >> 7;
            a = static_cast<std::uint8_t>((a << 1) | (f & C));
            setFlags(static_cast<std::uint8_t>(keep | (a & (X | Y)) | carry));
            break;
        }
        case 3: {
            const std::uint8_t carry = a & 1;
            a = static_cast<std::uint8_t>((a >> 1) | ((f & C) << 7));
            setFlags(static_cast<std::uint8_t>(keep | (a & (X | Y)) | carry));
            break;
        }
        case 4: daa(); break;
        case 5:
            a = static_cast<std::uint8_t>(~a);
            setFlags(static_cast<std::uint8_t>((f & (S | Z | PV | C)) | H | N | (a & (X | Y))));
            break;
        case 6: // SCF: X and Y are ((Q xor F) or A), see Patrik Rak's research
            setFlags(static_cast<std::uint8_t>(keep | C | (((q ^ f) | a) & (X | Y))));
            break;
        default: // CCF
            setFlags(static_cast<std::uint8_t>(keep | ((f & C) ? H : C) | (((q ^ f) | a) & (X | Y))));
            break;
        }
    }

    void executeX3(int y, int z, int p, bool qBit)
    {
        switch (z) {
        case 0: // RET cc
            tick(1);
            if (condition(y)) {
                pc = pop();
                wz = pc;
            }
            break;
        case 1:
            if (!qBit) { // POP rp2
                const std::uint16_t value = pop();
                if (p == 3) {
                    a = static_cast<std::uint8_t>(value >> 8);
                    f = static_cast<std::uint8_t>(value);
                } else {
                    pair(p) = value;
                }
                break;
            }
            switch (p) {
            case 0: // RET
                pc = pop();
                wz = pc;
                break;
            case 1: { // EXX
                std::uint16_t t = bc;
                bc = bc2;
                bc2 = t;
                t = de;
                de = de2;
                de2 = t;
                t = hl;
                hl = hl2;
                hl2 = t;
                break;
            }
            case 2: pc = *xy_; break; // JP (HL)
            default:                 // LD SP,HL
                tick(2);
                sp = *xy_;
                break;
            }
            break;
        case 2: { // JP cc,nn
            const std::uint16_t target = fetchWord();
            wz = target;
            if (condition(y))
                pc = target;
            break;
        }
        case 3:
            switch (y) {
            case 0: // JP nn
                pc = wz = fetchWord();
                break;
            case 2: { // OUT (n),A
                const std::uint8_t n = fetchByte();
                output(static_cast<std::uint16_t>((a << 8) | n), a);
                wz = static_cast<std::uint16_t>(((n + 1) & 0xFF) | (a << 8));
                break;
            }
            case 3: { // IN A,(n)
                const auto port = static_cast<std::uint16_t>((a << 8) | fetchByte());
                a = input(port);
                wz = static_cast<std::uint16_t>(port + 1);
                break;
            }
            case 4: { // EX (SP),HL
                const std::uint8_t lo = read(sp);
                const std::uint8_t hi = read(static_cast<std::uint16_t>(sp + 1));
                tick(1);
                write(static_cast<std::uint16_t>(sp + 1), static_cast<std::uint8_t>(*xy_ >> 8));
                write(sp, static_cast<std::uint8_t>(*xy_));
                tick(2);
                *xy_ = wz = static_cast<std::uint16_t>(lo | (hi << 8));
                break;
            }
            case 5: { // EX DE,HL (never IX/IY)
                const std::uint16_t t = de;
                de = hl;
                hl = t;
                break;
            }
            case 6: iff1 = iff2 = false; break; // DI
            case 7:                             // EI
                iff1 = iff2 = true;
                afterEi = true;
                break;
            default: break; // CB is handled in execute()
            }
            break;
        case 4: { // CALL cc,nn
            const std::uint16_t target = fetchWord();
            wz = target;
            if (condition(y)) {
                tick(1);
                push(pc);
                pc = target;
            }
            break;
        }
        case 5:
            if (!qBit) { // PUSH rp2
                tick(1);
                push(p == 3 ? static_cast<std::uint16_t>((a << 8) | f) : pair(p));
            } else if (p == 0) { // CALL nn
                const std::uint16_t target = fetchWord();
                wz = target;
                tick(1);
                push(pc);
                pc = target;
            }
            break; // DD, ED, FD are handled in execute()
        case 6: alu(y, fetchByte()); break;
        default: // RST
            tick(1);
            push(pc);
            pc = wz = static_cast<std::uint16_t>(y * 8);
            break;
        }
    }

    void executeCb()
    {
        if (indexed_) {
            // DD CB d op: the op byte is read like an operand (no M1, R not incremented).
            const auto d = static_cast<std::int8_t>(fetchByte());
            const std::uint8_t op = fetchByte();
            tick(2);
            const auto address = static_cast<std::uint16_t>(*xy_ + d);
            wz = address;
            const std::uint8_t value = read(address);
            tick(1);
            const std::uint8_t result = cbOperation(op, value, static_cast<std::uint8_t>(address >> 8));
            if ((op >> 6) != 1) {
                write(address, result);
                if ((op & 7) != 6)
                    setRegPlain(op & 7, result); // undocumented: also stored in a register
            }
            return;
        }
        const std::uint8_t op = fetchOpcode();
        const int z = op & 7;
        if (z == 6) {
            const std::uint8_t value = read(hl);
            tick(1);
            const std::uint8_t result = cbOperation(op, value, static_cast<std::uint8_t>(wz >> 8));
            if ((op >> 6) != 1)
                write(hl, result);
        } else {
            setReg(z, cbOperation(op, reg(z), reg(z)));
        }
    }

    void executeEd(std::uint8_t op)
    {
        const int x = op >> 6;
        const int y = (op >> 3) & 7;
        const int z = op & 7;
        const int p = y >> 1;
        const bool qBit = y & 1;

        if (x == 2 && z <= 3 && y >= 4) {
            executeBlock(y, z);
            return;
        }
        if (x != 1)
            return; // invalid: acts as two NOPs

        switch (z) {
        case 0: { // IN r,(C)
            const std::uint8_t value = input(bc);
            wz = static_cast<std::uint16_t>(bc + 1);
            if (y != 6)
                setReg(y, value);
            setFlags(static_cast<std::uint8_t>((f & C) | kSz53p[value]));
            break;
        }
        case 1: // OUT (C),r  (OUT (C),0 for y = 6)
            output(bc, y == 6 ? 0 : reg(y));
            wz = static_cast<std::uint16_t>(bc + 1);
            break;
        case 2:
            if (qBit)
                adc16(pair(p));
            else
                sbc16(pair(p));
            break;
        case 3: {
            const std::uint16_t address = fetchWord();
            if (qBit) {
                const std::uint8_t lo = read(address);
                pair(p) = static_cast<std::uint16_t>(lo | (read(static_cast<std::uint16_t>(address + 1)) << 8));
            } else {
                write(address, static_cast<std::uint8_t>(pair(p)));
                write(static_cast<std::uint16_t>(address + 1), static_cast<std::uint8_t>(pair(p) >> 8));
            }
            wz = static_cast<std::uint16_t>(address + 1);
            break;
        }
        case 4: { // NEG
            const std::uint8_t value = a;
            a = 0;
            sub8(value, 0, true);
            break;
        }
        case 5: // RETN / RETI (both copy IFF2 to IFF1)
            iff1 = iff2;
            pc = pop();
            wz = pc;
            break;
        case 6: {
            static constexpr std::uint8_t kModes[4] = {0, 0, 1, 2};
            im = kModes[y & 3];
            break;
        }
        default:
            switch (y) {
            case 0: // LD I,A
                tick(1);
                i = a;
                break;
            case 1: // LD R,A
                tick(1);
                r = a;
                break;
            case 2: // LD A,I
            case 3: // LD A,R
                tick(1);
                a = y == 2 ? i : r;
                setFlags(static_cast<std::uint8_t>((f & C) | kSz53[a] | (iff2 ? PV : 0)));
                afterLdAir = true;
                break;
            case 4: { // RRD
                const std::uint8_t value = read(hl);
                tick(4);
                write(hl, static_cast<std::uint8_t>((a << 4) | (value >> 4)));
                a = static_cast<std::uint8_t>((a & 0xF0) | (value & 0x0F));
                setFlags(static_cast<std::uint8_t>((f & C) | kSz53p[a]));
                wz = static_cast<std::uint16_t>(hl + 1);
                break;
            }
            case 5: { // RLD
                const std::uint8_t value = read(hl);
                tick(4);
                write(hl, static_cast<std::uint8_t>((value << 4) | (a & 0x0F)));
                a = static_cast<std::uint8_t>((a & 0xF0) | (value >> 4));
                setFlags(static_cast<std::uint8_t>((f & C) | kSz53p[a]));
                wz = static_cast<std::uint16_t>(hl + 1);
                break;
            }
            default: break; // NOP
            }
            break;
        }
    }

    // LDI CPI INI OUTI / LDD CPD IND OUTD / and their repeating forms.
    void executeBlock(int y, int z)
    {
        const int step = (y & 1) ? -1 : 1;
        const bool repeat = y >= 6;
        switch (z) {
        case 0: { // LD
            const std::uint8_t value = read(hl);
            write(de, value);
            tick(2);
            hl = static_cast<std::uint16_t>(hl + step);
            de = static_cast<std::uint16_t>(de + step);
            --bc;
            const auto n = static_cast<std::uint8_t>(value + a);
            setFlags(static_cast<std::uint8_t>((f & (S | Z | C)) | (bc ? PV : 0) | (n & X) | ((n << 4) & Y)));
            if (repeat && bc)
                repeatBlock();
            break;
        }
        case 1: { // CP
            const std::uint8_t value = read(hl);
            tick(5);
            hl = static_cast<std::uint16_t>(hl + step);
            --bc;
            const auto result = static_cast<std::uint8_t>(a - value);
            const auto half = static_cast<std::uint8_t>((a ^ value ^ result) & H);
            const auto n = static_cast<std::uint8_t>(result - (half ? 1 : 0));
            setFlags(static_cast<std::uint8_t>((f & C) | N | (result & S) | (result == 0 ? Z : 0) | half |
                                               (bc ? PV : 0) | (n & X) | ((n << 4) & Y)));
            wz = static_cast<std::uint16_t>(wz + step);
            if (repeat && bc && result != 0)
                repeatBlock();
            break;
        }
        case 2: { // IN
            tick(1);
            const std::uint8_t value = input(bc);
            wz = static_cast<std::uint16_t>(bc + step);
            bc = static_cast<std::uint16_t>(bc - 0x100);
            write(hl, value);
            hl = static_cast<std::uint16_t>(hl + step);
            blockIoFlags(value, static_cast<unsigned>(value) + ((bc + step) & 0xFF));
            if (repeat && (bc >> 8))
                repeatIo(value);
            break;
        }
        default: { // OUT
            tick(1);
            const std::uint8_t value = read(hl);
            bc = static_cast<std::uint16_t>(bc - 0x100);
            wz = static_cast<std::uint16_t>(bc + step);
            output(bc, value);
            hl = static_cast<std::uint16_t>(hl + step);
            blockIoFlags(value, static_cast<unsigned>(value) + (hl & 0xFF));
            if (repeat && (bc >> 8))
                repeatIo(value);
            break;
        }
        }
    }

    void blockIoFlags(std::uint8_t value, unsigned k)
    {
        const auto b = static_cast<std::uint8_t>(bc >> 8);
        std::uint8_t flags = static_cast<std::uint8_t>(kSz53[b] | ((value & 0x80) ? N : 0));
        if (k > 0xFF)
            flags |= H | C;
        flags |= kSz53p[static_cast<std::uint8_t>((k & 7) ^ b)] & PV;
        setFlags(flags);
    }

    // A repeating block instruction that has not finished goes back to its own first byte;
    // the extra internal cycles set WZ to PC + 1 and leak PC's high byte into X and Y.
    void repeatBlock()
    {
        tick(5);
        pc = static_cast<std::uint16_t>(pc - 2);
        wz = static_cast<std::uint16_t>(pc + 1);
        f = static_cast<std::uint8_t>((f & ~(X | Y)) | ((pc >> 8) & (X | Y)));
    }

    // INIR / INDR / OTIR / OTDR that repeat also change P/V and H (David Banks, 2018).
    void repeatIo(std::uint8_t value)
    {
        repeatBlock();
        const auto b = static_cast<std::uint8_t>(bc >> 8);
        const auto oddParity = [](unsigned v) { return (kSz53p[v & 0xFF] & PV) ? 0 : PV; };
        if (f & C) {
            f &= static_cast<std::uint8_t>(~H);
            if (value & 0x80) {
                f ^= static_cast<std::uint8_t>(oddParity((b - 1) & 7));
                if ((b & 0x0F) == 0x00)
                    f |= H;
            } else {
                f ^= static_cast<std::uint8_t>(oddParity((b + 1) & 7));
                if ((b & 0x0F) == 0x0F)
                    f |= H;
            }
        } else {
            f ^= static_cast<std::uint8_t>(oddParity(b & 7));
        }
    }

    Bus& bus_;
    std::uint16_t* xy_ = &hl; // HL, IX or IY: the register the current prefix selects
    bool indexed_ = false;    // current instruction has a DD / FD prefix
    bool flagsWritten_ = false;
    bool nmiLine_ = false;
    bool nmiPending_ = false;
    bool intLine_ = false;
};

} // namespace emu::cpu
