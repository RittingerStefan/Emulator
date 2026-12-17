#include "emu/cpu/Mos6502Disassembler.h"

#include "emu/cpu/Mos6502Opcodes.h"

#include <cstdio>

namespace emu::cpu::m6502 {

Disassembly disassemble(std::uint16_t pc, std::span<const std::uint8_t> bytes)
{
    const auto byte = [&](std::size_t i) -> unsigned { return i < bytes.size() ? bytes[i] : 0u; };
    const std::uint8_t opcode = static_cast<std::uint8_t>(byte(0));
    const Opcode info = kOpcodes[opcode];
    const unsigned b1 = byte(1);
    const unsigned word = b1 | (byte(2) << 8);

    char operand[24] = {};
    switch (info.mode) {
    case Mode::Imp: break;
    case Mode::Acc: std::snprintf(operand, sizeof operand, " A"); break;
    case Mode::Imm: std::snprintf(operand, sizeof operand, " #$%02X", b1); break;
    case Mode::Zp: std::snprintf(operand, sizeof operand, " $%02X", b1); break;
    case Mode::Zpx: std::snprintf(operand, sizeof operand, " $%02X,X", b1); break;
    case Mode::Zpy: std::snprintf(operand, sizeof operand, " $%02X,Y", b1); break;
    case Mode::Abs: std::snprintf(operand, sizeof operand, " $%04X", word); break;
    case Mode::Abx: std::snprintf(operand, sizeof operand, " $%04X,X", word); break;
    case Mode::Aby: std::snprintf(operand, sizeof operand, " $%04X,Y", word); break;
    case Mode::Ind: std::snprintf(operand, sizeof operand, " ($%04X)", word); break;
    case Mode::Izx: std::snprintf(operand, sizeof operand, " ($%02X,X)", b1); break;
    case Mode::Izy: std::snprintf(operand, sizeof operand, " ($%02X),Y", b1); break;
    case Mode::Rel: {
        const auto target = static_cast<std::uint16_t>(pc + 2 + static_cast<std::int8_t>(b1));
        std::snprintf(operand, sizeof operand, " $%04X", static_cast<unsigned>(target));
        break;
    }
    }

    Disassembly result;
    if (!isDocumented(opcode))
        result.text = "*";
    result.text += mnemonic(info.op);
    result.text += operand;
    result.length = instructionLength(info.mode);
    result.isCall = info.op == Op::JSR;
    return result;
}

} // namespace emu::cpu::m6502
