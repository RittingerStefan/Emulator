#pragma once

// emu::IDebugger for the NES: CPU and PPU registers, the CPU/PPU address spaces and the
// cartridge memories, 6502 disassembly, and viewers for pattern tables, nametables, sprites
// and the palette.

#include "emu/Debug.h"

#include <array>
#include <vector>

namespace emu::systems::nes {

class NesSystem;

class NesDebugger final : public IDebugger {
public:
    enum Region : int { CpuBus, InternalRam, PpuBus, NametableRam, Oam, PaletteRam, PrgRom, Chr, PrgRam };
    enum View : int { PatternTables, Nametables, Sprites, Palette };

    explicit NesDebugger(NesSystem& nes);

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

private:
    Pixel colour(std::uint8_t paletteIndex);
    std::array<Pixel, 32> colours();
    // The 8 two-bit pixels of one tile row, leftmost first.
    std::array<std::uint8_t, 8> tileRow(std::uint16_t patternBase, std::uint8_t tile, int y);
    void renderPatternTables(int palette, FrameBuffer& out);
    void renderNametables(bool overlay, FrameBuffer& out);
    void renderSprites(bool outlines, FrameBuffer& out);
    void renderPalette(FrameBuffer& out);
    int spriteAt(int x, int y);

    NesSystem& nes_;
    std::vector<MemoryRegion> regions_;
    std::vector<int> regionIds_; // Region of each entry in regions_ (PRG RAM may be absent)
    std::vector<DebugView> views_;
};

} // namespace emu::systems::nes
