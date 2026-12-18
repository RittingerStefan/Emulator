#pragma once

// emu::IDebugger for the Master System, Game Gear and SG-1000: Z80, VDP and mapper registers,
// the CPU address space and every memory, Z80 disassembly, and viewers for the tiles, the name
// table, the sprites and the palette, in mode 4 and in the TMS9918 modes.

#include "emu/Debug.h"

#include <array>
#include <vector>

namespace emu::systems::sms {

class SmsSystem;

class SmsDebugger final : public IDebugger {
public:
    enum Region : int { CpuBus, Ram, Vram, Cram, Rom, CartRam };
    enum View : int { Tiles, NameTable, Sprites, Palette };

    explicit SmsDebugger(SmsSystem& sms);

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
    // Colour index (0-15) of pixel (x, y) of a pattern, without flipping.
    int patternPixel(int pattern, int x, int y) const;
    std::uint16_t nameTableBase() const;
    int nameTableRows() const;
    std::uint16_t satBase() const;
    void renderTiles(int palette, FrameBuffer& out);
    void renderNameTable(bool window, FrameBuffer& out);
    void renderSprites(bool outlines, FrameBuffer& out);
    void renderPalette(FrameBuffer& out);
    int spriteAt(int x, int y) const;

    // The same viewers in the TMS9918 modes (SG-1000, or SG-1000 games on a Master System).
    bool tmsMode() const;
    void renderTmsTiles(FrameBuffer& out);
    void renderTmsNameTable(FrameBuffer& out);
    void renderTmsSprites(bool outlines, FrameBuffer& out);
    int tmsSpriteAt(int x, int y) const;
    std::string describeTms(int view, int x, int y);

    SmsSystem& sms_;
    std::vector<MemoryRegion> regions_;
    std::vector<Region> regionKinds_; // what each entry of regions_ shows
    std::vector<DebugView> views_;
};

} // namespace emu::systems::sms
