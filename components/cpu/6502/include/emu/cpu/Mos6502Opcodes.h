#pragma once

// Opcode table of the NMOS 6502, shared by the CPU core and the disassembler.
// Includes the undocumented ("illegal") opcodes, which some NES and Atari 2600 games use.
//
// Reference: "No More Secrets - NMOS 6510 Unintended Opcodes" (groepaz), NESdev Wiki.

#include <array>
#include <cstdint>

namespace emu::cpu::m6502 {

enum class Mode : std::uint8_t {
    Imp, // implied
    Acc, // accumulator          ASL A
    Imm, // immediate            LDA #$12
    Zp,  // zero page            LDA $12
    Zpx, // zero page,X          LDA $12,X
    Zpy, // zero page,Y          LDX $12,Y
    Abs, // absolute             LDA $1234
    Abx, // absolute,X           LDA $1234,X
    Aby, // absolute,Y           LDA $1234,Y
    Ind, // indirect             JMP ($1234)
    Izx, // indexed indirect     LDA ($12,X)
    Izy, // indirect indexed     LDA ($12),Y
    Rel, // relative             BNE label
};

enum class Op : std::uint8_t {
    // documented
    ADC, AND, ASL, BCC, BCS, BEQ, BIT, BMI, BNE, BPL, BRK, BVC, BVS, CLC, CLD, CLI, CLV, CMP, CPX,
    CPY, DEC, DEX, DEY, EOR, INC, INX, INY, JMP, JSR, LDA, LDX, LDY, LSR, NOP, ORA, PHA, PHP, PLA,
    PLP, ROL, ROR, RTI, RTS, SBC, SEC, SED, SEI, STA, STX, STY, TAX, TAY, TSX, TXA, TXS, TYA,
    // undocumented, stable
    SLO, RLA, SRE, RRA, SAX, LAX, DCP, ISC, ANC, ALR, ARR, SBX, LAS,
    // undocumented, unstable on real hardware (emulated with the commonly measured behaviour)
    ANE, LXA, SHA, SHX, SHY, TAS,
    // halts the CPU
    JAM,
};

inline constexpr std::array<const char*, 76> kMnemonics = {
    "ADC", "AND", "ASL", "BCC", "BCS", "BEQ", "BIT", "BMI", "BNE", "BPL", "BRK", "BVC", "BVS",
    "CLC", "CLD", "CLI", "CLV", "CMP", "CPX", "CPY", "DEC", "DEX", "DEY", "EOR", "INC", "INX",
    "INY", "JMP", "JSR", "LDA", "LDX", "LDY", "LSR", "NOP", "ORA", "PHA", "PHP", "PLA", "PLP",
    "ROL", "ROR", "RTI", "RTS", "SBC", "SEC", "SED", "SEI", "STA", "STX", "STY", "TAX", "TAY",
    "TSX", "TXA", "TXS", "TYA", "SLO", "RLA", "SRE", "RRA", "SAX", "LAX", "DCP", "ISC", "ANC",
    "ALR", "ARR", "SBX", "LAS", "ANE", "LXA", "SHA", "SHX", "SHY", "TAS", "JAM",
};

constexpr const char* mnemonic(Op op) { return kMnemonics[static_cast<std::size_t>(op)]; }

struct Opcode {
    Op op;
    Mode mode;
};

// clang-format off
inline constexpr std::array<Opcode, 256> kOpcodes = [] {
    using enum Op;
    using enum Mode;
    return std::array<Opcode, 256>{{
    //  x0         x1         x2         x3         x4         x5         x6         x7         x8         x9         xA         xB         xC         xD         xE         xF
    {BRK,Imp},{ORA,Izx},{JAM,Imp},{SLO,Izx},{NOP,Zp },{ORA,Zp },{ASL,Zp },{SLO,Zp },{PHP,Imp},{ORA,Imm},{ASL,Acc},{ANC,Imm},{NOP,Abs},{ORA,Abs},{ASL,Abs},{SLO,Abs}, // 0x
    {BPL,Rel},{ORA,Izy},{JAM,Imp},{SLO,Izy},{NOP,Zpx},{ORA,Zpx},{ASL,Zpx},{SLO,Zpx},{CLC,Imp},{ORA,Aby},{NOP,Imp},{SLO,Aby},{NOP,Abx},{ORA,Abx},{ASL,Abx},{SLO,Abx}, // 1x
    {JSR,Abs},{AND,Izx},{JAM,Imp},{RLA,Izx},{BIT,Zp },{AND,Zp },{ROL,Zp },{RLA,Zp },{PLP,Imp},{AND,Imm},{ROL,Acc},{ANC,Imm},{BIT,Abs},{AND,Abs},{ROL,Abs},{RLA,Abs}, // 2x
    {BMI,Rel},{AND,Izy},{JAM,Imp},{RLA,Izy},{NOP,Zpx},{AND,Zpx},{ROL,Zpx},{RLA,Zpx},{SEC,Imp},{AND,Aby},{NOP,Imp},{RLA,Aby},{NOP,Abx},{AND,Abx},{ROL,Abx},{RLA,Abx}, // 3x
    {RTI,Imp},{EOR,Izx},{JAM,Imp},{SRE,Izx},{NOP,Zp },{EOR,Zp },{LSR,Zp },{SRE,Zp },{PHA,Imp},{EOR,Imm},{LSR,Acc},{ALR,Imm},{JMP,Abs},{EOR,Abs},{LSR,Abs},{SRE,Abs}, // 4x
    {BVC,Rel},{EOR,Izy},{JAM,Imp},{SRE,Izy},{NOP,Zpx},{EOR,Zpx},{LSR,Zpx},{SRE,Zpx},{CLI,Imp},{EOR,Aby},{NOP,Imp},{SRE,Aby},{NOP,Abx},{EOR,Abx},{LSR,Abx},{SRE,Abx}, // 5x
    {RTS,Imp},{ADC,Izx},{JAM,Imp},{RRA,Izx},{NOP,Zp },{ADC,Zp },{ROR,Zp },{RRA,Zp },{PLA,Imp},{ADC,Imm},{ROR,Acc},{ARR,Imm},{JMP,Ind},{ADC,Abs},{ROR,Abs},{RRA,Abs}, // 6x
    {BVS,Rel},{ADC,Izy},{JAM,Imp},{RRA,Izy},{NOP,Zpx},{ADC,Zpx},{ROR,Zpx},{RRA,Zpx},{SEI,Imp},{ADC,Aby},{NOP,Imp},{RRA,Aby},{NOP,Abx},{ADC,Abx},{ROR,Abx},{RRA,Abx}, // 7x
    {NOP,Imm},{STA,Izx},{NOP,Imm},{SAX,Izx},{STY,Zp },{STA,Zp },{STX,Zp },{SAX,Zp },{DEY,Imp},{NOP,Imm},{TXA,Imp},{ANE,Imm},{STY,Abs},{STA,Abs},{STX,Abs},{SAX,Abs}, // 8x
    {BCC,Rel},{STA,Izy},{JAM,Imp},{SHA,Izy},{STY,Zpx},{STA,Zpx},{STX,Zpy},{SAX,Zpy},{TYA,Imp},{STA,Aby},{TXS,Imp},{TAS,Aby},{SHY,Abx},{STA,Abx},{SHX,Aby},{SHA,Aby}, // 9x
    {LDY,Imm},{LDA,Izx},{LDX,Imm},{LAX,Izx},{LDY,Zp },{LDA,Zp },{LDX,Zp },{LAX,Zp },{TAY,Imp},{LDA,Imm},{TAX,Imp},{LXA,Imm},{LDY,Abs},{LDA,Abs},{LDX,Abs},{LAX,Abs}, // Ax
    {BCS,Rel},{LDA,Izy},{JAM,Imp},{LAX,Izy},{LDY,Zpx},{LDA,Zpx},{LDX,Zpy},{LAX,Zpy},{CLV,Imp},{LDA,Aby},{TSX,Imp},{LAS,Aby},{LDY,Abx},{LDA,Abx},{LDX,Aby},{LAX,Aby}, // Bx
    {CPY,Imm},{CMP,Izx},{NOP,Imm},{DCP,Izx},{CPY,Zp },{CMP,Zp },{DEC,Zp },{DCP,Zp },{INY,Imp},{CMP,Imm},{DEX,Imp},{SBX,Imm},{CPY,Abs},{CMP,Abs},{DEC,Abs},{DCP,Abs}, // Cx
    {BNE,Rel},{CMP,Izy},{JAM,Imp},{DCP,Izy},{NOP,Zpx},{CMP,Zpx},{DEC,Zpx},{DCP,Zpx},{CLD,Imp},{CMP,Aby},{NOP,Imp},{DCP,Aby},{NOP,Abx},{CMP,Abx},{DEC,Abx},{DCP,Abx}, // Dx
    {CPX,Imm},{SBC,Izx},{NOP,Imm},{ISC,Izx},{CPX,Zp },{SBC,Zp },{INC,Zp },{ISC,Zp },{INX,Imp},{SBC,Imm},{NOP,Imp},{SBC,Imm},{CPX,Abs},{SBC,Abs},{INC,Abs},{ISC,Abs}, // Ex
    {BEQ,Rel},{SBC,Izy},{JAM,Imp},{ISC,Izy},{NOP,Zpx},{SBC,Zpx},{INC,Zpx},{ISC,Zpx},{SED,Imp},{SBC,Aby},{NOP,Imp},{ISC,Aby},{NOP,Abx},{SBC,Abx},{INC,Abx},{ISC,Abx}, // Fx
    }};
}();
// clang-format on

// True for the 151 documented opcodes.
constexpr bool isDocumented(std::uint8_t opcode)
{
    const Op op = kOpcodes[opcode].op;
    if (op == Op::NOP)
        return opcode == 0xEA;
    if (op == Op::SBC)
        return opcode != 0xEB;
    return op < Op::SLO;
}

// Instruction length in bytes, including the opcode.
constexpr int instructionLength(Mode mode)
{
    switch (mode) {
    case Mode::Imp:
    case Mode::Acc: return 1;
    case Mode::Abs:
    case Mode::Abx:
    case Mode::Aby:
    case Mode::Ind: return 3;
    default: return 2;
    }
}

} // namespace emu::cpu::m6502
