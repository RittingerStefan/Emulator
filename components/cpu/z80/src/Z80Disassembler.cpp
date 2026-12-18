#include "emu/cpu/Z80Disassembler.h"

#include <cstdio>
#include <string_view>

namespace emu::cpu::z80 {

namespace {

constexpr std::string_view kCond[] = {"NZ", "Z", "NC", "C", "PO", "PE", "P", "M"};
constexpr std::string_view kAlu[] = {"ADD A,", "ADC A,", "SUB ", "SBC A,", "AND ", "XOR ", "OR ", "CP "};
constexpr std::string_view kRot[] = {"RLC", "RRC", "RL", "RR", "SLA", "SRA", "SLL", "SRL"};
constexpr std::string_view kAccOps[] = {"RLCA", "RRCA", "RLA", "RRA", "DAA", "CPL", "SCF", "CCF"};
constexpr std::string_view kBlock[4][4] = {
    {"LDI", "CPI", "INI", "OUTI"},
    {"LDD", "CPD", "IND", "OUTD"},
    {"LDIR", "CPIR", "INIR", "OTIR"},
    {"LDDR", "CPDR", "INDR", "OTDR"},
};

std::string hex8(unsigned v)
{
    char buf[8];
    std::snprintf(buf, sizeof buf, "$%02X", v & 0xFF);
    return buf;
}

std::string hex16(unsigned v)
{
    char buf[8];
    std::snprintf(buf, sizeof buf, "$%04X", v & 0xFFFF);
    return buf;
}

class Decoder {
public:
    Decoder(std::uint16_t pc, std::span<const std::uint8_t> bytes) : pc_(pc), bytes_(bytes) {}

    Disassembly run()
    {
        std::uint8_t op = next();
        if (op == 0xDD || op == 0xFD) {
            const std::uint8_t following = peek();
            if (following == 0xDD || following == 0xFD || following == 0xED) {
                result_.text = "*NOP"; // a prefix followed by another prefix does nothing
                result_.length = 1;
                return result_;
            }
            index_ = op == 0xDD ? "IX" : "IY";
            op = next();
        }
        if (op == 0xCB)
            cb();
        else if (op == 0xED)
            ed(next());
        else
            main(op);
        result_.length = static_cast<int>(pos_);
        return result_;
    }

private:
    std::uint8_t byteAt(std::size_t i) const { return i < bytes_.size() ? bytes_[i] : 0; }
    std::uint8_t next() { return byteAt(pos_++); }
    std::uint8_t peek() const { return byteAt(pos_); }

    std::string imm8() { return hex8(next()); }
    std::string imm16()
    {
        const unsigned lo = next();
        return hex16(lo | (next() << 8));
    }

    bool indexed() const { return !index_.empty(); }

    // (HL), or (IX+d) reading the displacement.
    std::string memoryOperand()
    {
        if (!indexed())
            return "(HL)";
        const auto d = static_cast<std::int8_t>(next());
        return displaced(d);
    }

    std::string displaced(int d) const
    {
        char buf[16];
        std::snprintf(buf, sizeof buf, "(%s%c$%02X)", index_.c_str(), d < 0 ? '-' : '+', d < 0 ? -d : d);
        return buf;
    }

    // r[] name; `plain` disables the IXH/IXL substitution.
    std::string reg(int index, bool plain = false)
    {
        static constexpr std::string_view kNames[] = {"B", "C", "D", "E", "H", "L", "(HL)", "A"};
        if (index == 6)
            return memoryOperand();
        if (indexed() && !plain && (index == 4 || index == 5)) {
            undocumented_ = true;
            return index_ + (index == 4 ? "H" : "L");
        }
        return std::string(kNames[index]);
    }

    std::string pair(int index) const
    {
        static constexpr std::string_view kNames[] = {"BC", "DE", "HL", "SP"};
        if (index == 2 && indexed())
            return index_;
        return std::string(kNames[index]);
    }

    std::string pair2(int index) const { return index == 3 ? "AF" : pair(index); }
    std::string hlName() const { return indexed() ? index_ : "HL"; }

    void emit(std::string text)
    {
        result_.text = undocumented_ ? "*" + text : std::move(text);
    }

    std::string relative()
    {
        const auto e = static_cast<std::int8_t>(next());
        return hex16(static_cast<unsigned>(pc_ + pos_ + e));
    }

    void main(std::uint8_t op)
    {
        const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1;
        const bool q = y & 1;
        switch (x) {
        case 0:
            switch (z) {
            case 0:
                switch (y) {
                case 0: emit("NOP"); break;
                case 1: emit("EX AF,AF'"); break;
                case 2: emit("DJNZ " + relative()); break;
                case 3: emit("JR " + relative()); break;
                default: emit("JR " + std::string(kCond[y - 4]) + "," + relative()); break;
                }
                break;
            case 1:
                if (!q)
                    emit("LD " + pair(p) + "," + imm16());
                else
                    emit("ADD " + hlName() + "," + pair(p));
                break;
            case 2:
                switch (y) {
                case 0: emit("LD (BC),A"); break;
                case 1: emit("LD A,(BC)"); break;
                case 2: emit("LD (DE),A"); break;
                case 3: emit("LD A,(DE)"); break;
                case 4: emit("LD (" + imm16() + ")," + hlName()); break;
                case 5: emit("LD " + hlName() + ",(" + imm16() + ")"); break;
                case 6: emit("LD (" + imm16() + "),A"); break;
                default: emit("LD A,(" + imm16() + ")"); break;
                }
                break;
            case 3: emit(std::string(q ? "DEC " : "INC ") + pair(p)); break;
            case 4: emit("INC " + reg(y)); break;
            case 5: emit("DEC " + reg(y)); break;
            case 6: {
                const std::string target = reg(y);
                emit("LD " + target + "," + imm8());
                break;
            }
            default: emit(std::string(kAccOps[y])); break;
            }
            break;
        case 1:
            if (y == 6 && z == 6) {
                emit("HALT");
            } else {
                const bool memory = y == 6 || z == 6;
                const std::string dst = reg(y, memory);
                const std::string src = reg(z, memory);
                emit("LD " + dst + "," + src);
            }
            break;
        case 2: emit(std::string(kAlu[y]) + reg(z)); break;
        default:
            switch (z) {
            case 0: emit("RET " + std::string(kCond[y])); break;
            case 1:
                if (!q) {
                    emit("POP " + pair2(p));
                } else {
                    static constexpr std::string_view kOps[] = {"RET", "EXX", "", ""};
                    if (p == 2)
                        emit("JP (" + hlName() + ")");
                    else if (p == 3)
                        emit("LD SP," + hlName());
                    else
                        emit(std::string(kOps[p]));
                }
                break;
            case 2: emit("JP " + std::string(kCond[y]) + "," + imm16()); break;
            case 3:
                switch (y) {
                case 0: emit("JP " + imm16()); break;
                case 2: emit("OUT (" + imm8() + "),A"); break;
                case 3: emit("IN A,(" + imm8() + ")"); break;
                case 4: emit("EX (SP)," + hlName()); break;
                case 5: emit("EX DE,HL"); break;
                case 6: emit("DI"); break;
                default: emit("EI"); break;
                }
                break;
            case 4:
                emit("CALL " + std::string(kCond[y]) + "," + imm16());
                result_.isCall = true;
                break;
            case 5:
                if (!q) {
                    emit("PUSH " + pair2(p));
                } else {
                    emit("CALL " + imm16());
                    result_.isCall = true;
                }
                break;
            case 6: emit(std::string(kAlu[y]) + imm8()); break;
            default:
                emit("RST " + hex8(static_cast<unsigned>(y * 8)));
                result_.isCall = true;
                break;
            }
            break;
        }
    }

    void cb()
    {
        int d = 0;
        if (indexed())
            d = static_cast<std::int8_t>(next());
        const std::uint8_t op = next();
        const int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
        std::string operand;
        if (indexed()) {
            operand = displaced(d);
            if (z != 6 && x != 1) { // also stored in a register
                undocumented_ = true;
                static constexpr std::string_view kNames[] = {"B", "C", "D", "E", "H", "L", "", "A"};
                operand += "," + std::string(kNames[z]);
            }
        } else {
            operand = reg(z);
        }
        if (x == 0 && y == 6)
            undocumented_ = true; // SLL
        switch (x) {
        case 0: emit(std::string(kRot[y]) + " " + operand); break;
        case 1: emit("BIT " + std::to_string(y) + "," + operand); break;
        case 2: emit("RES " + std::to_string(y) + "," + operand); break;
        default: emit("SET " + std::to_string(y) + "," + operand); break;
        }
    }

    void ed(std::uint8_t op)
    {
        index_.clear(); // a DD/FD prefix has no effect on ED instructions
        const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1;
        const bool q = y & 1;
        if (x == 2 && z <= 3 && y >= 4) {
            emit(std::string(kBlock[y - 4][z]));
            result_.isCall = y >= 6;
            return;
        }
        if (x != 1) {
            undocumented_ = true;
            emit("NOP");
            return;
        }
        static constexpr std::string_view kNames[] = {"B", "C", "D", "E", "H", "L", "", "A"};
        switch (z) {
        case 0:
            if (y == 6) {
                undocumented_ = true;
                emit("IN (C)");
            } else {
                emit("IN " + std::string(kNames[y]) + ",(C)");
            }
            break;
        case 1:
            if (y == 6) {
                undocumented_ = true;
                emit("OUT (C),0");
            } else {
                emit("OUT (C)," + std::string(kNames[y]));
            }
            break;
        case 2: emit(std::string(q ? "ADC HL," : "SBC HL,") + pair(p)); break;
        case 3:
            if (q)
                emit("LD " + pair(p) + ",(" + imm16() + ")");
            else
                emit("LD (" + imm16() + ")," + pair(p));
            break;
        case 4:
            undocumented_ = y != 0;
            emit("NEG");
            break;
        case 5:
            undocumented_ = y != 0 && y != 1;
            emit(y == 1 ? "RETI" : "RETN");
            break;
        case 6: {
            static constexpr std::string_view kModes[] = {"0", "0", "1", "2"};
            undocumented_ = y >= 4 || y == 1;
            emit("IM " + std::string(kModes[y & 3]));
            break;
        }
        default: {
            static constexpr std::string_view kOps[] = {"LD I,A", "LD R,A", "LD A,I", "LD A,R", "RRD", "RLD", "NOP", "NOP"};
            undocumented_ = y >= 6;
            emit(std::string(kOps[y]));
            break;
        }
        }
    }

    std::uint16_t pc_;
    std::span<const std::uint8_t> bytes_;
    std::size_t pos_ = 0;
    std::string index_; // "", "IX" or "IY"
    bool undocumented_ = false;
    Disassembly result_;
};

} // namespace

Disassembly disassemble(std::uint16_t pc, std::span<const std::uint8_t> bytes)
{
    return Decoder(pc, bytes).run();
}

} // namespace emu::cpu::z80
