#pragma once

// emu::IDebugger for CHIP-8: registers, memory, disassembly and breakpoints.

#include "emu/Debug.h"

#include <cstdint>
#include <string>
#include <vector>

namespace emu::systems::chip8 {

class Chip8System;

// Disassembles the instruction `op` (Cowgod's mnemonics, e.g. "LD V1, #2A").
std::string disassemble(std::uint16_t op);

class Chip8Debugger final : public IDebugger {
public:
    explicit Chip8Debugger(Chip8System& system);

    std::vector<RegisterInfo> registers() override;
    void setRegister(std::size_t index, std::uint64_t value) override;
    std::uint32_t programCounter() override;

    const std::vector<MemoryRegion>& memoryRegions() override { return regions_; }
    std::uint8_t peek(int region, std::uint32_t address) override;
    void poke(int region, std::uint32_t address, std::uint8_t value) override;

    Instruction disassemble(std::uint32_t address) override;
    void stepInstruction() override;
    DebugControl& control() override;

private:
    Chip8System& system_;
    std::vector<MemoryRegion> regions_;
};

} // namespace emu::systems::chip8
