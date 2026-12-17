#pragma once

// 6502 disassembler (for the debugger, traces and test diagnostics).

#include <cstdint>
#include <span>
#include <string>

namespace emu::cpu::m6502 {

struct Disassembly {
    std::string text; // e.g. "LDA $1234,X"; undocumented opcodes are prefixed with '*'
    int length = 1;   // instruction length in bytes
    bool isCall = false; // JSR
};

// `bytes` holds the opcode followed by up to two operand bytes; missing operand bytes are
// treated as zero. `pc` is the opcode's address, used to resolve branch targets.
Disassembly disassemble(std::uint16_t pc, std::span<const std::uint8_t> bytes);

} // namespace emu::cpu::m6502
