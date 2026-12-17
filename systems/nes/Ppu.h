#pragma once

// Ricoh 2C02 picture processing unit (NTSC), emulated one dot at a time.
//
// 341 dots x 262 scanlines per frame: 240 visible lines, a post-render line, vertical blank
// (lines 241-260) and the pre-render line 261. Background and sprite fetches happen on the
// same dots as on hardware, so mappers watching the PPU address bus (MMC3) see the right
// sequence. Sprite evaluation is done in one go at dot 257 rather than spread over dots
// 65-256, which only matters to programs that modify OAM mid-scanline.
//
// Reference: NESdev Wiki "PPU rendering", "PPU scrolling" (loopy's registers), "PPU registers".

#include "Mapper.h"

#include <array>
#include <cstdint>

namespace emu::systems::nes {

class Ppu {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 240;
    static constexpr int kDotsPerLine = 341;
    static constexpr int kPreRenderLine = 261;

    void connect(Mapper* mapper) { mapper_ = mapper; }
    void reset(bool hard);

    // Advances one dot.
    void tick();

    // CPU access to $2000-$3FFF (mirrored every 8 bytes).
    std::uint8_t readRegister(std::uint16_t address);
    void writeRegister(std::uint16_t address, std::uint8_t value);

    // NMI output (active high): vertical blank flag AND the NMI enable bit.
    bool nmi() const { return (status_ & kVblank) && (ctrl_ & 0x80); }

    // Set when vertical blank starts, i.e. a complete picture is in pixels().
    bool frameReady() const { return frameReady_; }
    void clearFrameReady() { frameReady_ = false; }

    // 256x240 palette indices: bits 0-5 colour, bits 6-8 colour emphasis.
    const std::array<std::uint16_t, kWidth * kHeight>& pixels() const { return pixels_; }

    int scanline() const { return scanline_; }
    int dot() const { return dot_; }
    std::uint64_t frame() const { return frame_; }

    // --- debugger access: no side effects, no time passing ------------------------------
    struct Registers {
        std::uint8_t ctrl, mask, status, oamAddr;
        std::uint16_t v, t;
        std::uint8_t fineX;
        bool w;
    };
    Registers registers() const { return {ctrl_, mask_, status_, oamAddr_, v_, t_, fineX_, w_}; }
    // PPU address space $0000-$3FFF (pattern tables, nametables, palette).
    std::uint8_t peekMemory(std::uint16_t address) const;
    void pokeMemory(std::uint16_t address, std::uint8_t value);
    std::array<std::uint8_t, 256>& oam() { return oam_; }
    std::array<std::uint8_t, 32>& paletteRam() { return palette_; }
    std::array<std::uint8_t, 4096>& nametableRam() { return vram_; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("nes.ppu");
        ar.io(self.ctrl_);
        ar.io(self.mask_);
        ar.io(self.status_);
        ar.io(self.oamAddr_);
        ar.io(self.oam_);
        ar.io(self.v_);
        ar.io(self.t_);
        ar.io(self.fineX_);
        ar.io(self.w_);
        ar.io(self.readBuffer_);
        ar.io(self.openBus_);
        ar.io(self.openBusRefreshed_);
        ar.io(self.palette_);
        ar.io(self.vram_);
        ar.io(self.ntLatch_);
        ar.io(self.atLatch_);
        ar.io(self.patLoLatch_);
        ar.io(self.patHiLatch_);
        ar.io(self.bgLo_);
        ar.io(self.bgHi_);
        ar.io(self.atLo_);
        ar.io(self.atHi_);
        ar.io(self.secondary_);
        ar.io(self.secondaryCount_);
        ar.io(self.secondaryHasZero_);
        ar.io(self.spriteCount_);
        ar.io(self.spriteZeroOnLine_);
        ar.io(self.spriteX_);
        ar.io(self.spriteAttr_);
        ar.io(self.spriteLo_);
        ar.io(self.spriteHi_);
        ar.io(self.scanline_);
        ar.io(self.dot_);
        ar.io(self.frame_);
        ar.io(self.totalDots_);
        ar.io(self.oddFrame_);
        ar.io(self.suppressVblank_);
        ar.io(self.frameReady_);
        // pixels_ is not saved: frames end at vertical blank, and every visible line is redrawn
        // during the next frame.
    }

private:
    static constexpr std::uint8_t kVblank = 0x80;
    static constexpr std::uint8_t kSpriteZeroHit = 0x40;
    static constexpr std::uint8_t kSpriteOverflow = 0x20;

    bool renderingEnabled() const { return mask_ & 0x18; }
    std::uint8_t memoryRead(std::uint16_t address);
    void memoryWrite(std::uint16_t address, std::uint8_t value);
    std::uint8_t& paletteEntry(std::uint16_t address);

    void renderingDot();
    void outputPixel();
    void evaluateSprites();
    void fetchSprite(int slot, int step);
    void incrementX();
    void incrementY();
    void loadShifters();
    void incrementVramAddress();
    std::uint8_t openBus() const;
    void driveOpenBus(std::uint8_t value, std::uint8_t mask);

    Mapper* mapper_ = nullptr;

    // registers
    std::uint8_t ctrl_ = 0;
    std::uint8_t mask_ = 0;
    std::uint8_t status_ = 0;
    std::uint8_t oamAddr_ = 0;
    std::array<std::uint8_t, 256> oam_{};
    std::uint16_t v_ = 0; // current VRAM address (loopy v)
    std::uint16_t t_ = 0; // temporary VRAM address (loopy t)
    std::uint8_t fineX_ = 0;
    bool w_ = false;      // first/second write toggle of $2005/$2006
    std::uint8_t readBuffer_ = 0;
    // The register data bus keeps the last value driven onto it ("open bus"); each bit decays
    // to 0 about 600 ms after it was last driven.
    std::uint8_t openBus_ = 0;
    std::array<std::uint64_t, 8> openBusRefreshed_{}; // frame number of the last refresh, per bit

    std::array<std::uint8_t, 32> palette_{};
    std::array<std::uint8_t, 4096> vram_{}; // nametables (2 KiB used unless four-screen)

    // background pipeline
    std::uint8_t ntLatch_ = 0;
    std::uint8_t atLatch_ = 0;
    std::uint8_t patLoLatch_ = 0;
    std::uint8_t patHiLatch_ = 0;
    std::uint16_t bgLo_ = 0;
    std::uint16_t bgHi_ = 0;
    std::uint16_t atLo_ = 0;
    std::uint16_t atHi_ = 0;

    // sprites: secondary OAM (found during this line), and the 8 sprite units (this line)
    std::array<std::uint8_t, 32> secondary_{};
    std::uint8_t secondaryCount_ = 0;
    bool secondaryHasZero_ = false;
    std::uint8_t spriteCount_ = 0;
    bool spriteZeroOnLine_ = false;
    std::array<std::uint8_t, 8> spriteX_{};
    std::array<std::uint8_t, 8> spriteAttr_{};
    std::array<std::uint8_t, 8> spriteLo_{};
    std::array<std::uint8_t, 8> spriteHi_{};

    // timing
    int scanline_ = 0;
    int dot_ = 0;
    std::uint64_t frame_ = 0;
    std::uint64_t totalDots_ = 0;
    bool oddFrame_ = false;
    bool suppressVblank_ = false;
    bool frameReady_ = false;

    std::array<std::uint16_t, kWidth * kHeight> pixels_{};
};

} // namespace emu::systems::nes
