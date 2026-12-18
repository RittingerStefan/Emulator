#pragma once

// The Sega Master System / Game Gear video display processor (315-5246 "SMS 2" VDP and the
// Game Gear's 315-5378), and its ancestor, the TI TMS9918A of the SG-1000.
//
// Mode 4 (the SMS mode) with the 192, 224 and 240-line screens, the TMS9918 modes (Graphic I /
// II, Text, Multicolor), line and frame interrupts, the V and H counters, sprite overflow and
// collision flags, and the Game Gear's 12-bit palette. As a TMS9918A it has only the TMS9918
// modes, 8 registers, the frame interrupt and its fixed 15-colour palette.
//
// The picture is drawn one scanline at a time, at the start of each line, with the registers
// as they are at that moment: raster effects done from the line interrupt (the common case)
// work, changes in the middle of a line take effect on the next one.
//
// Reference: Charles MacDonald, "Sega Master System VDP documentation" (2002).

#include "emu/Video.h"

#include <array>
#include <cstdint>

namespace emu::systems::sms {

class Vdp {
public:
    static constexpr int kWidth = 256;
    static constexpr int kMaxHeight = 240;
    static constexpr int kLinesPerFrame = 262; // NTSC
    static constexpr int kCyclesPerLine = 228; // CPU cycles

    enum class Chip { Sms, GameGear, Tms9918 };
    void setChip(Chip chip) { chip_ = chip; }
    bool gameGear() const { return chip_ == Chip::GameGear; }
    bool tms9918() const { return chip_ == Chip::Tms9918; }
    int registerCount() const { return tms9918() ? 8 : 11; }

    void reset();

    // --- ports ------------------------------------------------------------------------
    std::uint8_t readData();
    void writeData(std::uint8_t value);
    std::uint8_t readControl(); // status flags; clears them and the pending interrupts
    void writeControl(std::uint8_t value);
    std::uint8_t vCounter() const;
    std::uint8_t hCounter() const { return hLatch_; }
    // Latches the H counter (TH input changed), `cycle` = CPU cycles into the current line.
    void latchHCounter(int cycle);

    // --- timing -----------------------------------------------------------------------
    // Called at the start of every scanline: draws it (if visible), runs the line counter
    // and sets the frame interrupt flag.
    void beginLine(int line);
    int line() const { return line_; }

    // The VDP's /INT output.
    bool irq() const
    {
        return ((status_ & 0x80) && (regs_[1] & 0x20)) || (lineIrqPending_ && (regs_[0] & 0x10) && !tms9918());
    }

    // Lines of the active display: 192, 224 or 240.
    int activeHeight() const;
    bool mode4() const { return !tms9918() && (regs_[0] & 0x04); }

    // The visible picture, 256 x activeHeight() (Game Gear: 160 x 144 window), as ARGB.
    // Valid after the last active line has been drawn.
    FrameView picture() const;

    // --- inspection (debugger) ----------------------------------------------------------
    const std::array<std::uint8_t, 0x4000>& vram() const { return vram_; }
    std::array<std::uint8_t, 0x4000>& vram() { return vram_; }
    const std::array<std::uint8_t, 64>& cram() const { return cram_; }
    std::array<std::uint8_t, 64>& cram() { return cram_; }
    int cramSize() const { return tms9918() ? 0 : gameGear() ? 64 : 32; }
    const std::array<std::uint8_t, 16>& registers() const { return regs_; }
    void setRegister(int index, std::uint8_t value) { writeRegister(index, value); }
    std::uint16_t address() const { return address_; }
    std::uint8_t code() const { return code_; }
    std::uint8_t status() const { return status_; }
    std::uint8_t lineCounter() const { return lineCounter_; }
    bool lineIrqPending() const { return lineIrqPending_; }
    std::uint8_t readBuffer() const { return buffer_; }
    // Background of one line (0-191) in the TMS9918 modes, as colours 0-15 (0 = transparent).
    void tmsBackground(int line, std::array<std::uint8_t, kWidth>& colours) const;
    bool textMode() const { return !mode4() && (regs_[1] & 0x10); }
    // Colour of palette entry 0-31 (CRAM, or the fixed TMS9918 palette in the legacy modes:
    // the SMS VDP's approximation of it, or the real one on a TMS9918A).
    Pixel colour(int index) const;

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("vdp");
        ar.io(self.vram_);
        ar.io(self.cram_);
        ar.io(self.regs_);
        ar.io(self.address_);
        ar.io(self.code_);
        ar.io(self.secondByte_);
        ar.io(self.latch_);
        ar.io(self.buffer_);
        ar.io(self.cramLatch_);
        ar.io(self.status_);
        ar.io(self.lineIrqPending_);
        ar.io(self.lineCounter_);
        ar.io(self.vScroll_);
        ar.io(self.hLatch_);
        ar.io(self.line_);
        ar.io(self.frameHeight_);
    }

private:
    void writeRegister(int index, std::uint8_t value);
    void drawLine(int line);
    void drawMode4(int line, Pixel* out);
    void drawTms(int line, Pixel* out);
    void drawTmsSprites(int line, std::array<std::uint8_t, kWidth>& colours);

    Chip chip_ = Chip::Sms;

    std::array<std::uint8_t, 0x4000> vram_{};
    std::array<std::uint8_t, 64> cram_{};
    std::array<std::uint8_t, 16> regs_{};
    std::uint16_t address_ = 0;
    std::uint8_t code_ = 0;
    bool secondByte_ = false; // the next control write is the second byte of a command
    std::uint8_t latch_ = 0;  // first byte of a command
    std::uint8_t buffer_ = 0; // read-ahead buffer
    std::uint8_t cramLatch_ = 0;
    std::uint8_t status_ = 0; // bit 7 frame IRQ, 6 sprite overflow, 5 collision, 4-0 fifth sprite (TMS)
    bool lineIrqPending_ = false;
    std::uint8_t lineCounter_ = 0xFF;
    std::uint8_t vScroll_ = 0; // vertical scroll in use for the current frame
    std::uint8_t hLatch_ = 0;
    int line_ = 0;
    int frameHeight_ = 192; // active height of the picture being drawn

    std::array<Pixel, kWidth * kMaxHeight> pixels_{};
};

} // namespace emu::systems::sms
