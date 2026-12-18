#include "Vdp.h"

namespace emu::systems::sms {

namespace {

// The 16 TMS9918 colours as the SMS VDP shows them in the legacy modes (6-bit SMS colours).
constexpr std::array<std::uint8_t, 16> kTmsColours = {
    0x00, 0x00, 0x08, 0x0C, 0x10, 0x30, 0x01, 0x3C, 0x02, 0x03, 0x05, 0x0F, 0x04, 0x33, 0x15, 0x3F,
};

// The TMS9918A's own colours (colour 0 is transparent and shows black when used as backdrop).
// Values from Sean Young's TMS9918 documentation.
constexpr std::array<Pixel, 16> kTms9918Palette = {
    rgb(0x00, 0x00, 0x00), rgb(0x00, 0x00, 0x00), rgb(0x21, 0xC8, 0x42), rgb(0x5E, 0xDC, 0x78),
    rgb(0x54, 0x55, 0xED), rgb(0x7D, 0x76, 0xFC), rgb(0xD4, 0x52, 0x4D), rgb(0x42, 0xEB, 0xF5),
    rgb(0xFC, 0x55, 0x54), rgb(0xFF, 0x79, 0x78), rgb(0xD4, 0xC1, 0x54), rgb(0xE6, 0xCE, 0x80),
    rgb(0x21, 0xB0, 0x3B), rgb(0xC9, 0x5B, 0xBA), rgb(0xCC, 0xCC, 0xCC), rgb(0xFF, 0xFF, 0xFF),
};

// --BBGGRR, 2 bits per component.
Pixel smsColour(std::uint8_t c)
{
    const auto level = [](int v) { return static_cast<std::uint8_t>(v * 85); };
    return rgb(level(c & 3), level((c >> 2) & 3), level((c >> 4) & 3));
}

// ----BBBB GGGGRRRR, 4 bits per component.
Pixel ggColour(std::uint8_t lo, std::uint8_t hi)
{
    return rgb(static_cast<std::uint8_t>((lo & 0x0F) * 17), static_cast<std::uint8_t>((lo >> 4) * 17),
               static_cast<std::uint8_t>((hi & 0x0F) * 17));
}

} // namespace

void Vdp::reset()
{
    // Register values the SMS BIOS leaves behind; games started without a BIOS expect them.
    // The SG-1000 has no BIOS: its games set up every register themselves.
    if (tms9918())
        regs_.fill(0);
    else
        regs_ = {0x36, 0x80, 0xFF, 0xFF, 0xFF, 0xFF, 0xFB, 0x00, 0x00, 0x00, 0xFF, 0, 0, 0, 0, 0};
    vram_.fill(0);
    cram_.fill(0);
    address_ = 0;
    code_ = 0;
    secondByte_ = false;
    latch_ = 0;
    buffer_ = 0;
    cramLatch_ = 0;
    status_ = 0;
    lineIrqPending_ = false;
    lineCounter_ = 0xFF;
    vScroll_ = 0;
    hLatch_ = 0;
    line_ = 0;
    frameHeight_ = 192;
    pixels_.fill(rgb(0, 0, 0));
}

// --- ports ----------------------------------------------------------------------------

std::uint8_t Vdp::readData()
{
    secondByte_ = false;
    const std::uint8_t value = buffer_;
    buffer_ = vram_[address_];
    address_ = (address_ + 1) & 0x3FFF;
    return value;
}

void Vdp::writeData(std::uint8_t value)
{
    secondByte_ = false;
    if (code_ == 3 && !tms9918()) {
        if (gameGear()) {
            // 12-bit colours are written in pairs: even addresses fill a latch, odd ones store
            // the latch and the new byte.
            if (address_ & 1) {
                cram_[address_ & 0x3E] = cramLatch_;
                cram_[address_ & 0x3F] = value;
            } else {
                cramLatch_ = value;
            }
        } else {
            cram_[address_ & 0x1F] = value;
        }
    } else {
        vram_[address_] = value;
    }
    buffer_ = value; // writes also load the read buffer
    address_ = (address_ + 1) & 0x3FFF;
}

std::uint8_t Vdp::readControl()
{
    secondByte_ = false;
    const std::uint8_t value = status_;
    status_ &= 0x1F;
    lineIrqPending_ = false;
    return value;
}

void Vdp::writeControl(std::uint8_t value)
{
    if (tms9918()) {
        // The first byte only waits in the latch. Second byte: bit 7 = register write
        // (register in bits 0-2), else the high address bits, bit 6 = write (0: read ahead).
        if (!secondByte_) {
            latch_ = value;
            secondByte_ = true;
            return;
        }
        secondByte_ = false;
        if (value & 0x80) {
            writeRegister(value & 0x07, latch_);
            return;
        }
        code_ = value >> 6;
        address_ = static_cast<std::uint16_t>(((value & 0x3F) << 8) | latch_);
        if (code_ == 0) {
            buffer_ = vram_[address_];
            address_ = (address_ + 1) & 0x3FFF;
        }
        return;
    }
    if (!secondByte_) {
        latch_ = value;
        address_ = static_cast<std::uint16_t>((address_ & 0x3F00) | value);
        secondByte_ = true;
        return;
    }
    secondByte_ = false;
    code_ = value >> 6;
    address_ = static_cast<std::uint16_t>(((value & 0x3F) << 8) | latch_);
    if (code_ == 0) {
        buffer_ = vram_[address_];
        address_ = (address_ + 1) & 0x3FFF;
    } else if (code_ == 2) {
        writeRegister(value & 0x0F, latch_);
    }
}

void Vdp::writeRegister(int index, std::uint8_t value)
{
    if (index < registerCount())
        regs_[static_cast<std::size_t>(index)] = value;
}

std::uint8_t Vdp::vCounter() const
{
    // The counter jumps back after the bottom border so that it fits in 8 bits.
    switch (activeHeight()) {
    case 224: return static_cast<std::uint8_t>(line_ <= 0xEA ? line_ : line_ - 6);
    case 240: return static_cast<std::uint8_t>(line_);
    default: return static_cast<std::uint8_t>(line_ <= 0xDA ? line_ : line_ - 6);
    }
}

void Vdp::latchHCounter(int cycle)
{
    // 342 pixels per line; the counter shows pixel / 2 and skips from $93 to $E9.
    const int pixel = cycle * 342 / kCyclesPerLine;
    int h = pixel >> 1;
    if (h > 0x93)
        h += 0xE9 - 0x94;
    hLatch_ = static_cast<std::uint8_t>(h);
}

int Vdp::activeHeight() const
{
    if (!mode4() || !(regs_[0] & 0x02))
        return 192;
    const bool m1 = regs_[1] & 0x10;
    const bool m3 = regs_[1] & 0x08;
    if (m1 && !m3)
        return 224;
    if (m3 && !m1)
        return 240;
    return 192;
}

// --- timing ---------------------------------------------------------------------------

void Vdp::beginLine(int line)
{
    line_ = line;
    if (line == 0) {
        // Vertical scroll changes made during the active display wait for the next frame.
        vScroll_ = regs_[9];
        frameHeight_ = activeHeight();
    }
    if (line < frameHeight_)
        drawLine(line);

    const int height = activeHeight();
    if (tms9918()) {
        // No line counter on the TMS9918A.
    } else if (line <= height) {
        if (lineCounter_ == 0) {
            lineCounter_ = regs_[10];
            lineIrqPending_ = true;
        } else {
            --lineCounter_;
        }
    } else {
        lineCounter_ = regs_[10];
    }
    if (line == height + 1)
        status_ |= 0x80;
}

FrameView Vdp::picture() const
{
    if (gameGear()) {
        const int top = (frameHeight_ - 144) / 2;
        return {pixels_.data() + top * kWidth + 48, 160, 144, kWidth};
    }
    return {pixels_.data(), kWidth, frameHeight_, kWidth};
}

Pixel Vdp::colour(int index) const
{
    index &= 31;
    if (tms9918())
        return kTms9918Palette[static_cast<std::size_t>(index & 15)];
    if (!mode4())
        return smsColour(kTmsColours[static_cast<std::size_t>(index & 15)]);
    if (gameGear())
        return ggColour(cram_[static_cast<std::size_t>(index * 2)], cram_[static_cast<std::size_t>(index * 2 + 1)]);
    return smsColour(cram_[static_cast<std::size_t>(index)]);
}

// --- rendering ------------------------------------------------------------------------

void Vdp::drawLine(int line)
{
    Pixel* out = pixels_.data() + line * kWidth;
    if (!(regs_[1] & 0x40)) { // display blanked: backdrop colour only
        const Pixel backdrop = mode4() ? colour(16 + (regs_[7] & 0x0F)) : colour(regs_[7] & 0x0F);
        std::fill(out, out + kWidth, backdrop);
        return;
    }
    if (mode4())
        drawMode4(line, out);
    else
        drawTms(line, out);
}

void Vdp::drawMode4(int line, Pixel* out)
{
    std::array<Pixel, 32> palette;
    for (int i = 0; i < 32; ++i)
        palette[static_cast<std::size_t>(i)] = colour(i);
    const std::uint8_t backdrop = static_cast<std::uint8_t>(16 + (regs_[7] & 0x0F));

    // Background
    std::array<std::uint8_t, kWidth> bg;
    std::array<bool, kWidth> bgPriority{};
    bg.fill(backdrop);
    const bool tall = frameHeight_ != 192;
    const auto nameBase = static_cast<std::uint16_t>(tall ? (((regs_[2] & 0x0C) << 10) | 0x0700)
                                                          : ((regs_[2] & 0x0E) << 10));
    const std::uint8_t hScroll = ((regs_[0] & 0x40) && line < 16) ? 0 : regs_[8];
    const int fine = hScroll & 7;
    const int coarse = hScroll >> 3;
    for (int column = 0; column < 32; ++column) {
        const bool lockV = (regs_[0] & 0x80) && column >= 24;
        int row = line + (lockV ? 0 : vScroll_);
        row = tall ? (row & 0xFF) : (row % 224);
        const int nameColumn = (column - coarse) & 31;
        const int entryAddress = (nameBase + ((row >> 3) * 32 + nameColumn) * 2) & 0x3FFF;
        const int entry = vram_[static_cast<std::size_t>(entryAddress)] |
                          (vram_[static_cast<std::size_t>((entryAddress + 1) & 0x3FFF)] << 8);
        int tileY = row & 7;
        if (entry & 0x0400)
            tileY = 7 - tileY;
        const std::uint8_t* planes = &vram_[static_cast<std::size_t>(((entry & 0x1FF) * 32 + tileY * 4) & 0x3FFF)];
        const int paletteOffset = (entry & 0x0800) ? 16 : 0;
        const bool priority = entry & 0x1000;
        const bool hFlip = entry & 0x0200;
        for (int px = 0; px < 8; ++px) {
            const int x = column * 8 + fine + px;
            if (x >= kWidth)
                break;
            const int bit = hFlip ? px : 7 - px;
            const int c = ((planes[0] >> bit) & 1) | (((planes[1] >> bit) & 1) << 1) | (((planes[2] >> bit) & 1) << 2) |
                          (((planes[3] >> bit) & 1) << 3);
            bg[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(paletteOffset + c);
            bgPriority[static_cast<std::size_t>(x)] = priority && c != 0;
        }
    }

    // Sprites: up to 8 per line, earlier entries in the table in front.
    std::array<std::uint8_t, kWidth> sprites{};
    const int satBase = (regs_[5] & 0x7E) << 7;
    const int size = (regs_[1] & 0x02) ? 16 : 8;
    const int zoom = regs_[1] & 0x01;
    const int height = size << zoom;
    int found = 0;
    for (int i = 0; i < 64; ++i) {
        const int y = vram_[static_cast<std::size_t>(satBase + i)];
        if (!tall && y == 0xD0)
            break; // end-of-list marker (192-line mode only)
        const int row = (line - y - 1) & 0xFF;
        if (row >= height)
            continue;
        if (found == 8) {
            status_ |= 0x40; // overflow
            break;
        }
        ++found;
        int x = vram_[static_cast<std::size_t>(satBase + 0x80 + i * 2)];
        if (regs_[0] & 0x08)
            x -= 8;
        int tile = vram_[static_cast<std::size_t>(satBase + 0x81 + i * 2)];
        if (regs_[6] & 0x04)
            tile |= 0x100;
        int spriteRow = row >> zoom;
        if (size == 16) {
            tile = (tile & ~1) + (spriteRow >> 3);
            spriteRow &= 7;
        }
        const std::uint8_t* planes = &vram_[static_cast<std::size_t>((tile * 32 + spriteRow * 4) & 0x3FFF)];
        for (int px = 0; px < 8; ++px) {
            const int bit = 7 - px;
            const int c = ((planes[0] >> bit) & 1) | (((planes[1] >> bit) & 1) << 1) | (((planes[2] >> bit) & 1) << 2) |
                          (((planes[3] >> bit) & 1) << 3);
            if (!c)
                continue;
            for (int z = 0; z <= zoom; ++z) {
                const int sx = x + (px << zoom) + z;
                if (sx < 0 || sx >= kWidth)
                    continue;
                auto& slot = sprites[static_cast<std::size_t>(sx)];
                if (slot)
                    status_ |= 0x20; // collision
                else
                    slot = static_cast<std::uint8_t>(16 + c);
            }
        }
    }

    const bool maskColumn = regs_[0] & 0x20;
    for (int x = 0; x < kWidth; ++x) {
        std::uint8_t index = bg[static_cast<std::size_t>(x)];
        if (sprites[static_cast<std::size_t>(x)] && !bgPriority[static_cast<std::size_t>(x)])
            index = sprites[static_cast<std::size_t>(x)];
        if (maskColumn && x < 8)
            index = backdrop;
        out[x] = palette[index];
    }
}

void Vdp::drawTms(int line, Pixel* out)
{
    // Colours 0-15 of the fixed palette; 0 is transparent (shows the backdrop).
    std::array<std::uint8_t, kWidth> colours{};
    if (line < 192) {
        tmsBackground(line, colours);
        if (!textMode()) // no sprites in text mode
            drawTmsSprites(line, colours);
    }
    const int backdrop = regs_[7] & 0x0F;
    for (int x = 0; x < kWidth; ++x) {
        const int c = colours[static_cast<std::size_t>(x)];
        out[x] = colour(c ? c : backdrop);
    }
}

void Vdp::tmsBackground(int line, std::array<std::uint8_t, kWidth>& colours) const
{
    colours.fill(0);
    const bool m2 = regs_[0] & 0x02; // graphic II
    const bool m3 = regs_[1] & 0x08; // multicolor
    const int nameBase = (regs_[2] & 0x0F) << 10;
    const int patternBase = (regs_[4] & 0x07) << 11;

    if (textMode()) {
        // 40 columns of 6 pixels, 8-pixel borders; colours from register 7.
        const int fg = regs_[7] >> 4;
        const int bgc = regs_[7] & 0x0F;
        for (int col = 0; col < 40; ++col) {
            const int name = vram_[static_cast<std::size_t>((nameBase + (line >> 3) * 40 + col) & 0x3FFF)];
            const int bits = vram_[static_cast<std::size_t>((patternBase + name * 8 + (line & 7)) & 0x3FFF)];
            for (int px = 0; px < 6; ++px)
                colours[static_cast<std::size_t>(8 + col * 6 + px)] = static_cast<std::uint8_t>((bits & (0x80 >> px)) ? fg : bgc);
        }
        return;
    }
    const int tileRow = line >> 3;
    for (int col = 0; col < 32; ++col) {
        const int name = vram_[static_cast<std::size_t>((nameBase + tileRow * 32 + col) & 0x3FFF)];
        if (m3) {
            const int b = vram_[static_cast<std::size_t>((patternBase + name * 8 + (tileRow & 3) * 2 + ((line >> 2) & 1)) & 0x3FFF)];
            for (int px = 0; px < 8; ++px)
                colours[static_cast<std::size_t>(col * 8 + px)] = static_cast<std::uint8_t>(px < 4 ? b >> 4 : b & 0x0F);
            continue;
        }
        int bits = 0;
        int colour = 0;
        if (m2) {
            const int index = ((tileRow >> 3) << 8) | name;
            const int offset = index * 8 + (line & 7);
            bits = vram_[static_cast<std::size_t>(((regs_[4] & 0x04) << 11) | (offset & (((regs_[4] & 0x03) << 11) | 0x7FF)))];
            colour = vram_[static_cast<std::size_t>(((regs_[3] & 0x80) << 6) | (offset & (((regs_[3] & 0x7F) << 6) | 0x3F)))];
        } else {
            bits = vram_[static_cast<std::size_t>((patternBase + name * 8 + (line & 7)) & 0x3FFF)];
            colour = vram_[static_cast<std::size_t>(((regs_[3] << 6) + (name >> 3)) & 0x3FFF)];
        }
        for (int px = 0; px < 8; ++px)
            colours[static_cast<std::size_t>(col * 8 + px)] =
                static_cast<std::uint8_t>((bits & (0x80 >> px)) ? colour >> 4 : colour & 0x0F);
    }
}

void Vdp::drawTmsSprites(int line, std::array<std::uint8_t, kWidth>& colours)
{
    const int satBase = (regs_[5] & 0x7F) << 7;
    const int patternBase = (regs_[6] & 0x07) << 11;
    const int size = (regs_[1] & 0x02) ? 16 : 8;
    const int mag = regs_[1] & 0x01;
    const int height = size << mag;
    std::array<bool, kWidth> occupied{}; // a sprite pixel is here (for collisions)
    std::array<bool, kWidth> coloured{}; // a visible sprite pixel is here (for priority)
    int found = 0;
    for (int i = 0; i < 32; ++i) {
        const int base = satBase + i * 4;
        const int y = vram_[static_cast<std::size_t>(base)];
        if (y == 0xD0)
            break;
        const int row = (line - y - 1) & 0xFF;
        if (row >= height)
            continue;
        if (found == 4) { // fifth sprite: flag it and record its number
            if (!(status_ & 0x40))
                status_ = static_cast<std::uint8_t>((status_ & 0xA0) | 0x40 | i);
            break;
        }
        ++found;
        int x = vram_[static_cast<std::size_t>(base + 1)];
        int pattern = vram_[static_cast<std::size_t>(base + 2)];
        const int attr = vram_[static_cast<std::size_t>(base + 3)];
        if (attr & 0x80)
            x -= 32; // early clock
        if (size == 16)
            pattern &= 0xFC;
        const int r = row >> mag;
        for (int px = 0; px < size; ++px) {
            const int address = patternBase + pattern * 8 + r + (px >= 8 ? 16 : 0);
            if (!(vram_[static_cast<std::size_t>(address & 0x3FFF)] & (0x80 >> (px & 7))))
                continue;
            for (int z = 0; z <= mag; ++z) {
                const int sx = x + (px << mag) + z;
                if (sx < 0 || sx >= kWidth)
                    continue;
                const auto at = static_cast<std::size_t>(sx);
                if (occupied[at])
                    status_ |= 0x20;
                occupied[at] = true;
                // Colour 0 is transparent: sprites further down the table show through.
                if ((attr & 0x0F) && !coloured[at]) {
                    coloured[at] = true;
                    colours[at] = static_cast<std::uint8_t>(attr & 0x0F);
                }
            }
        }
    }
}

} // namespace emu::systems::sms
