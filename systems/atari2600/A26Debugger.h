#pragma once

// emu::IDebugger for the Atari 2600: 6507, TIA and RIOT registers, the CPU address space, RIOT
// RAM, the TIA write registers and the cartridge memories, 6502 disassembly, and two viewers:
// "Objects" (the playfield and the five movable objects as they are set up right now, laid out
// at their horizontal positions) and "Palette".

#include "emu/Debug.h"

#include <vector>

namespace emu::systems::atari2600 {

class Atari2600System;

class A26Debugger final : public IDebugger {
public:
    enum Region : int { CpuBus, RiotRam, TiaRegisters, CartRom, CartRam };
    enum View : int { Objects, Palette };

    explicit A26Debugger(Atari2600System& sys);

    // Rebuilds the memory region list for a newly loaded cartridge.
    void cartridgeChanged();

    std::vector<RegisterInfo> registers() override;
    void setRegister(std::size_t index, std::uint64_t value) override;
    std::uint32_t programCounter() override;

    const std::vector<MemoryRegion>& memoryRegions() override { return regions_; }
    std::uint8_t peek(int region, std::uint32_t address) override;
    void poke(int region, std::uint32_t address, std::uint8_t value) override;

    Instruction disassemble(std::uint32_t address) override;

    void stepInstruction() override;
    DebugControl& control() override;

    const std::vector<DebugView>& views() override { return views_; }
    void renderView(int view, std::span<const int> settings, FrameBuffer& out) override;
    std::string describeView(int view, std::span<const int> settings, int x, int y) override;

    // Left edge (visible pixel) where an object with this position counter starts drawing,
    // given the TIA's current horizontal position. `offset`: 5 for players, 4 for the others.
    int objectX(int counter, int offset) const;

private:
    void renderObjects(FrameBuffer& out);
    void renderPalette(bool pal, FrameBuffer& out);

    Atari2600System& sys_;
    std::vector<MemoryRegion> regions_;
    std::vector<int> regionIds_;
    std::vector<DebugView> views_;
};

} // namespace emu::systems::atari2600
