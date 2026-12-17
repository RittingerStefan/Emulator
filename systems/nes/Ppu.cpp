#include "Ppu.h"

namespace emu::systems::nes {

namespace {

std::uint8_t reverseBits(std::uint8_t b)
{
    b = static_cast<std::uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = static_cast<std::uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = static_cast<std::uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

} // namespace

void Ppu::reset(bool hard)
{
    ctrl_ = mask_ = 0;
    w_ = false;
    readBuffer_ = 0;
    if (hard) {
        status_ = 0;
        oamAddr_ = 0;
        v_ = t_ = 0;
        fineX_ = 0;
        openBus_ = 0;
        openBusRefreshed_.fill(0);
        oam_.fill(0);
        vram_.fill(0);
        palette_.fill(0x0F);
        scanline_ = 0;
        dot_ = 0;
        frame_ = 0;
        totalDots_ = 0;
        oddFrame_ = false;
        pixels_.fill(0x0F);
    }
    t_ = 0;
    fineX_ = 0;
    suppressVblank_ = false;
    frameReady_ = false;
    spriteCount_ = 0;
    secondaryCount_ = 0;
    spriteZeroOnLine_ = secondaryHasZero_ = false;
}

// --- memory ---------------------------------------------------------------------------

std::uint8_t& Ppu::paletteEntry(std::uint16_t address)
{
    std::uint16_t index = address & 0x1F;
    if ((index & 0x13) == 0x10) // $3F10/$3F14/$3F18/$3F1C mirror $3F00/$3F04/$3F08/$3F0C
        index &= 0x0F;
    return palette_[index];
}

std::uint8_t Ppu::peekMemory(std::uint16_t address) const
{
    address &= 0x3FFF;
    if (address < 0x2000)
        return mapper_->chrRead(address);
    if (address < 0x3F00)
        return vram_[mapper_->nametableIndex(address)];
    std::uint16_t index = address & 0x1F;
    if ((index & 0x13) == 0x10)
        index &= 0x0F;
    return palette_[index];
}

void Ppu::pokeMemory(std::uint16_t address, std::uint8_t value)
{
    address &= 0x3FFF;
    if (address < 0x2000)
        mapper_->chrWrite(address, value);
    else if (address < 0x3F00)
        vram_[mapper_->nametableIndex(address)] = value;
    else
        paletteEntry(address) = value & 0x3F;
}

std::uint8_t Ppu::memoryRead(std::uint16_t address)
{
    address &= 0x3FFF;
    mapper_->ppuBus(address, totalDots_);
    if (address < 0x2000)
        return mapper_->chrRead(address);
    if (address < 0x3F00)
        return vram_[mapper_->nametableIndex(address)];
    return paletteEntry(address);
}

void Ppu::memoryWrite(std::uint16_t address, std::uint8_t value)
{
    address &= 0x3FFF;
    mapper_->ppuBus(address, totalDots_);
    if (address < 0x2000)
        mapper_->chrWrite(address, value);
    else if (address < 0x3F00)
        vram_[mapper_->nametableIndex(address)] = value;
    else
        paletteEntry(address) = value & 0x3F;
}

// --- CPU interface --------------------------------------------------------------------

std::uint8_t Ppu::readRegister(std::uint16_t address)
{
    switch (address & 7) {
    case 2: {
        // Reading just before the flag would be set suppresses it (and the NMI) this frame.
        if (scanline_ == 241 && dot_ == 1)
            suppressVblank_ = true;
        const auto value = static_cast<std::uint8_t>((status_ & 0xE0) | (openBus() & 0x1F));
        status_ &= static_cast<std::uint8_t>(~kVblank);
        w_ = false;
        driveOpenBus(value, 0xE0);
        return value;
    }
    case 4: {
        std::uint8_t value = oam_[oamAddr_];
        if ((oamAddr_ & 3) == 2)
            value &= 0xE3; // attribute bytes have no bits 2-4
        driveOpenBus(value, 0xFF);
        return value;
    }
    case 7: {
        std::uint8_t value;
        if ((v_ & 0x3FFF) < 0x3F00) {
            value = readBuffer_;
            readBuffer_ = memoryRead(v_);
            driveOpenBus(value, 0xFF);
        } else {
            // Palette reads are immediate; the buffer gets the nametable byte "underneath".
            value = static_cast<std::uint8_t>((paletteEntry(v_) & 0x3F) | (openBus() & 0xC0));
            readBuffer_ = memoryRead(static_cast<std::uint16_t>(v_ - 0x1000));
            driveOpenBus(value, 0x3F);
        }
        incrementVramAddress();
        return value;
    }
    default:
        return openBus(); // write-only registers
    }
}

void Ppu::writeRegister(std::uint16_t address, std::uint8_t value)
{
    driveOpenBus(value, 0xFF);
    switch (address & 7) {
    case 0:
        ctrl_ = value;
        t_ = static_cast<std::uint16_t>((t_ & 0xF3FF) | ((value & 0x03) << 10));
        break;
    case 1: mask_ = value; break;
    case 3: oamAddr_ = value; break;
    case 4:
        if (renderingEnabled() && (scanline_ < 240 || scanline_ == kPreRenderLine)) {
            oamAddr_ = static_cast<std::uint8_t>(oamAddr_ + 4); // writes are ignored while rendering
        } else {
            oam_[oamAddr_++] = value;
        }
        break;
    case 5:
        if (!w_) {
            t_ = static_cast<std::uint16_t>((t_ & ~0x001F) | (value >> 3));
            fineX_ = value & 7;
        } else {
            t_ = static_cast<std::uint16_t>((t_ & ~0x73E0) | ((value & 0x07) << 12) | ((value & 0xF8) << 2));
        }
        w_ = !w_;
        break;
    case 6:
        if (!w_) {
            t_ = static_cast<std::uint16_t>((t_ & 0x00FF) | ((value & 0x3F) << 8));
        } else {
            t_ = static_cast<std::uint16_t>((t_ & 0xFF00) | value);
            v_ = t_;
            mapper_->ppuBus(v_ & 0x3FFF, totalDots_);
        }
        w_ = !w_;
        break;
    case 7:
        memoryWrite(v_, value);
        incrementVramAddress();
        break;
    default: break;
    }
}

void Ppu::incrementVramAddress()
{
    if (renderingEnabled() && (scanline_ < 240 || scanline_ == kPreRenderLine)) {
        // During rendering $2007 accesses bump the scroll counters instead.
        incrementX();
        incrementY();
    } else {
        v_ = static_cast<std::uint16_t>((v_ + ((ctrl_ & 0x04) ? 32 : 1)) & 0x7FFF);
        mapper_->ppuBus(v_ & 0x3FFF, totalDots_); // the new address appears on the PPU bus
    }
}

std::uint8_t Ppu::openBus() const
{
    constexpr std::uint64_t kDecayFrames = 36; // ~600 ms
    std::uint8_t value = 0;
    for (int bit = 0; bit < 8; ++bit)
        if ((openBus_ >> bit) & 1 && frame_ - openBusRefreshed_[static_cast<std::size_t>(bit)] < kDecayFrames)
            value |= static_cast<std::uint8_t>(1 << bit);
    return value;
}

void Ppu::driveOpenBus(std::uint8_t value, std::uint8_t mask)
{
    openBus_ = static_cast<std::uint8_t>((openBus_ & ~mask) | (value & mask));
    for (int bit = 0; bit < 8; ++bit)
        if ((mask >> bit) & 1)
            openBusRefreshed_[static_cast<std::size_t>(bit)] = frame_;
}

// --- rendering ------------------------------------------------------------------------

void Ppu::incrementX()
{
    if ((v_ & 0x001F) == 31) {
        v_ = static_cast<std::uint16_t>((v_ & ~0x001F) ^ 0x0400); // wrap into the next nametable
    } else {
        ++v_;
    }
}

void Ppu::incrementY()
{
    if ((v_ & 0x7000) != 0x7000) {
        v_ = static_cast<std::uint16_t>(v_ + 0x1000); // fine Y
        return;
    }
    v_ &= static_cast<std::uint16_t>(~0x7000);
    int y = (v_ & 0x03E0) >> 5;
    if (y == 29) {
        y = 0;
        v_ ^= 0x0800;
    } else if (y == 31) {
        y = 0; // attribute rows: wraps without switching nametables
    } else {
        ++y;
    }
    v_ = static_cast<std::uint16_t>((v_ & ~0x03E0) | (y << 5));
}

void Ppu::loadShifters()
{
    bgLo_ = static_cast<std::uint16_t>((bgLo_ & 0xFF00) | patLoLatch_);
    bgHi_ = static_cast<std::uint16_t>((bgHi_ & 0xFF00) | patHiLatch_);
    atLo_ = static_cast<std::uint16_t>((atLo_ & 0xFF00) | ((atLatch_ & 1) ? 0xFF : 0x00));
    atHi_ = static_cast<std::uint16_t>((atHi_ & 0xFF00) | ((atLatch_ & 2) ? 0xFF : 0x00));
}

void Ppu::evaluateSprites()
{
    const int height = (ctrl_ & 0x20) ? 16 : 8;
    secondaryCount_ = 0;
    secondaryHasZero_ = false;
    for (int n = 0; n < 64; ++n) {
        const int row = scanline_ - oam_[static_cast<std::size_t>(n * 4)];
        if (row < 0 || row >= height)
            continue;
        if (secondaryCount_ == 8) {
            status_ |= kSpriteOverflow;
            break;
        }
        for (int i = 0; i < 4; ++i)
            secondary_[static_cast<std::size_t>(secondaryCount_ * 4 + i)] = oam_[static_cast<std::size_t>(n * 4 + i)];
        if (n == 0)
            secondaryHasZero_ = true;
        ++secondaryCount_;
    }
}

// One of the four memory accesses of sprite slot `slot` (dots 257-320, eight per slot).
void Ppu::fetchSprite(int slot, int step)
{
    if (step < 2) {
        memoryRead(static_cast<std::uint16_t>(0x2000 | (v_ & 0x0FFF))); // unused nametable fetch
        return;
    }

    const bool present = slot < secondaryCount_;
    const std::size_t base = static_cast<std::size_t>(slot * 4);
    const int y = present ? secondary_[base] : 0xFF;
    int tile = present ? secondary_[base + 1] : 0xFF;
    const std::uint8_t attr = present ? secondary_[base + 2] : 0xFF;
    const bool tall = ctrl_ & 0x20;

    int row = present ? (scanline_ - y) : 0;
    if (present && (attr & 0x80))
        row = (tall ? 15 : 7) - row; // vertical flip
    std::uint16_t address;
    if (tall) {
        const int table = (tile & 1) ? 0x1000 : 0x0000;
        tile &= 0xFE;
        if (row >= 8) {
            ++tile;
            row -= 8;
        }
        address = static_cast<std::uint16_t>(table + tile * 16 + row);
    } else {
        address = static_cast<std::uint16_t>(((ctrl_ & 0x08) ? 0x1000 : 0) + tile * 16 + row);
    }

    std::uint8_t data = memoryRead(step == 2 ? address : static_cast<std::uint16_t>(address + 8));
    if (!present)
        data = 0;
    else if (attr & 0x40)
        data = reverseBits(data); // horizontal flip

    const auto s = static_cast<std::size_t>(slot);
    if (step == 2) {
        spriteLo_[s] = data;
    } else {
        spriteHi_[s] = data;
        spriteX_[s] = present ? secondary_[base + 3] : 0xFF;
        spriteAttr_[s] = attr;
    }
}

void Ppu::outputPixel()
{
    const int x = dot_ - 1;

    std::uint8_t bgPixel = 0;
    std::uint8_t bgPalette = 0;
    if ((mask_ & 0x08) && (x >= 8 || (mask_ & 0x02))) {
        const std::uint16_t bit = static_cast<std::uint16_t>(0x8000 >> fineX_);
        bgPixel = static_cast<std::uint8_t>(((bgLo_ & bit) ? 1 : 0) | ((bgHi_ & bit) ? 2 : 0));
        bgPalette = static_cast<std::uint8_t>(((atLo_ & bit) ? 1 : 0) | ((atHi_ & bit) ? 2 : 0));
    }

    std::uint8_t spPixel = 0;
    std::uint8_t spPalette = 0;
    bool spBehind = false;
    bool spZero = false;
    if ((mask_ & 0x10) && (x >= 8 || (mask_ & 0x04))) {
        for (int i = 0; i < spriteCount_; ++i) {
            const auto s = static_cast<std::size_t>(i);
            const int offset = x - spriteX_[s];
            if (offset < 0 || offset > 7)
                continue;
            const int shift = 7 - offset;
            const auto p = static_cast<std::uint8_t>(((spriteLo_[s] >> shift) & 1) | (((spriteHi_[s] >> shift) & 1) << 1));
            if (p == 0)
                continue;
            spPixel = p;
            spPalette = static_cast<std::uint8_t>((spriteAttr_[s] & 3) + 4);
            spBehind = spriteAttr_[s] & 0x20;
            spZero = i == 0 && spriteZeroOnLine_;
            break; // lower OAM index wins
        }
    }

    if (spZero && bgPixel && x != 255)
        status_ |= kSpriteZeroHit;

    std::uint16_t paletteAddress = 0;
    if (bgPixel && (!spPixel || spBehind))
        paletteAddress = static_cast<std::uint16_t>(bgPalette * 4 + bgPixel);
    else if (spPixel)
        paletteAddress = static_cast<std::uint16_t>(spPalette * 4 + spPixel);

    std::uint8_t color = paletteEntry(paletteAddress);
    if (mask_ & 0x01)
        color &= 0x30; // greyscale
    pixels_[static_cast<std::size_t>(scanline_ * kWidth + x)] = static_cast<std::uint16_t>(color | ((mask_ >> 5) << 6));
}

void Ppu::renderingDot()
{
    const bool visible = scanline_ < 240;

    // The shifters advance before the pixel is taken: dot 1 shows bit 15 as loaded on the
    // previous line, dot 2 the next bit, and so on.
    if ((dot_ >= 2 && dot_ <= 257) || (dot_ >= 322 && dot_ <= 337)) {
        bgLo_ = static_cast<std::uint16_t>(bgLo_ << 1);
        bgHi_ = static_cast<std::uint16_t>(bgHi_ << 1);
        atLo_ = static_cast<std::uint16_t>(atLo_ << 1);
        atHi_ = static_cast<std::uint16_t>(atHi_ << 1);
    }

    if (visible && dot_ >= 1 && dot_ <= 256)
        outputPixel();

    if ((dot_ >= 1 && dot_ <= 256) || (dot_ >= 321 && dot_ <= 336)) {
        switch (dot_ & 7) {
        case 1:
            if (dot_ != 1 && dot_ != 321)
                loadShifters();
            ntLatch_ = memoryRead(static_cast<std::uint16_t>(0x2000 | (v_ & 0x0FFF)));
            break;
        case 3: {
            const std::uint8_t at =
                memoryRead(static_cast<std::uint16_t>(0x23C0 | (v_ & 0x0C00) | ((v_ >> 4) & 0x38) | ((v_ >> 2) & 0x07)));
            const int shift = ((v_ >> 4) & 0x04) | (v_ & 0x02); // quadrant within the 32x32 block
            atLatch_ = static_cast<std::uint8_t>((at >> shift) & 3);
            break;
        }
        case 5:
            patLoLatch_ = memoryRead(static_cast<std::uint16_t>(((ctrl_ & 0x10) ? 0x1000 : 0) + ntLatch_ * 16 + ((v_ >> 12) & 7)));
            break;
        case 7:
            patHiLatch_ = memoryRead(static_cast<std::uint16_t>(((ctrl_ & 0x10) ? 0x1000 : 0) + ntLatch_ * 16 + ((v_ >> 12) & 7) + 8));
            break;
        case 0:
            incrementX();
            if (dot_ == 256)
                incrementY();
            break;
        }
    }

    if (dot_ == 257) {
        loadShifters();
        v_ = static_cast<std::uint16_t>((v_ & ~0x041F) | (t_ & 0x041F)); // horizontal position from t
        if (visible)
            evaluateSprites();
        else
            secondaryCount_ = 0; // no sprites on line 0
    }

    if (dot_ >= 257 && dot_ <= 320) {
        const int step = (dot_ - 257) & 7;
        if ((step & 1) == 0)
            fetchSprite((dot_ - 257) / 8, step / 2);
        if (dot_ == 320) {
            spriteCount_ = secondaryCount_;
            spriteZeroOnLine_ = secondaryHasZero_;
        }
    }

    if (dot_ == 337) // (dots 9, 17, ..., 249 and 329 reload in the fetch switch above)
        loadShifters();
    if (dot_ == 338 || dot_ == 340)
        ntLatch_ = memoryRead(static_cast<std::uint16_t>(0x2000 | (v_ & 0x0FFF))); // unused fetches

    if (scanline_ == kPreRenderLine && dot_ >= 280 && dot_ <= 304)
        v_ = static_cast<std::uint16_t>((v_ & ~0x7BE0) | (t_ & 0x7BE0)); // vertical position from t
}

void Ppu::tick()
{
    const bool renderLine = scanline_ < 240 || scanline_ == kPreRenderLine;

    if (scanline_ == kPreRenderLine && dot_ == 1)
        status_ &= static_cast<std::uint8_t>(~(kVblank | kSpriteZeroHit | kSpriteOverflow));

    if (renderLine && renderingEnabled()) {
        renderingDot();
    } else if (scanline_ < 240 && dot_ >= 1 && dot_ <= 256) {
        // Rendering off: the backdrop colour, or the palette entry v points at.
        const std::uint16_t address = (v_ & 0x3F00) == 0x3F00 ? v_ : 0x3F00;
        std::uint8_t color = paletteEntry(address);
        if (mask_ & 0x01)
            color &= 0x30;
        pixels_[static_cast<std::size_t>(scanline_ * kWidth + dot_ - 1)] =
            static_cast<std::uint16_t>(color | ((mask_ >> 5) << 6));
    }

    if (scanline_ == 241 && dot_ == 1) {
        if (!suppressVblank_)
            status_ |= kVblank;
        suppressVblank_ = false;
        frameReady_ = true;
    }

    ++totalDots_;
    // Odd frames skip the last dot of the pre-render line when rendering is on at dot 339
    // (blargg ppu_vbl_nmi 10-even_odd_timing).
    if (scanline_ == kPreRenderLine && dot_ == 339 && oddFrame_ && renderingEnabled())
        dot_ = 340;
    if (++dot_ == kDotsPerLine) {
        dot_ = 0;
        if (++scanline_ > kPreRenderLine) {
            scanline_ = 0;
            oddFrame_ = !oddFrame_;
            ++frame_;
        }
    }
}

} // namespace emu::systems::nes
