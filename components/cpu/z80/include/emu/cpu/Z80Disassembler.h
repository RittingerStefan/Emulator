#pragma once

// Z80 disassembler (for the debugger, traces and test diagnostics), Zilog syntax.

#include <cstdint>
#include <span>
#include <string>

namespace emu::cpu::z80 {

struct Disassembly {
    std::string text;    // e.g. "LD A,(IX+$05)"; undocumented forms are prefixed with '*'
    int length = 1;      // instruction length in bytes, prefixes included
    bool isCall = false; // CALL, RST and repeating block instructions: "step over" runs to
                         // the next instruction
};

// `bytes` holds the instruction (up to 4 bytes); missing bytes are treated as zero. `pc` is the
// address of the first byte, used to resolve relative jumps.
Disassembly disassemble(std::uint16_t pc, std::span<const std::uint8_t> bytes);

} // namespace emu::cpu::z80
