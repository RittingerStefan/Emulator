#include "SmsDebugger.h"

#include "SmsSystem.h"

#include "emu/cpu/Z80Disassembler.h"

#include <array>
#include <cstdio>

namespace emu::systems::sms {

namespace {

std::string hex(unsigned value, int digits)
{
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "$%0*X", digits, value);
    return buffer;
}

constexpr std::array<Pixel, 16> makeGrays()
{
    std::array<Pixel, 16> g{};
    for (int i = 0; i < 16; ++i)
        g[static_cast<std::size_t>(i)] = rgb(static_cast<std::uint8_t>(i * 17), static_cast<std::uint8_t>(i * 17),
                                             static_cast<std::uint8_t>(i * 17));
    return g;
}
constexpr std::array<Pixel, 16> kGrays = makeGrays();
constexpr Pixel kSpriteBackground = rgb(0x30, 0x30, 0x38);
constexpr Pixel kWindowColour = rgb(0xFF, 0x40, 0x40);

void drawRect(FrameBuffer& out, int x0, int y0, int w, int h, Pixel colour)
{
    // Wraps around the edges (the visible window over the name table).
    const auto plot = [&](int x, int y) {
        x = ((x % out.width()) + out.width()) % out.width();
        y = ((y % out.height()) + out.height()) % out.height();
        out.set(x, y, colour);
    };
    for (int i = 0; i < w; ++i) {
        plot(x0 + i, y0);
        plot(x0 + i, y0 + h - 1);
    }
    for (int i = 0; i < h; ++i) {
        plot(x0, y0 + i);
        plot(x0 + w - 1, y0 + i);
    }
}

} // namespace

SmsDebugger::SmsDebugger(SmsSystem& sms) : sms_(sms)
{
    DebugView tiles{"Tiles", 128, 256, {}};
    tiles.settings.push_back({"Palette", {"Background", "Sprites", "Grayscale"}, 0});
    DebugView names{"Name table", 256, 256, {}};
    names.settings.push_back({"Visible area", {"Hide", "Show"}, 1});
    DebugView sprites{"Sprites", 256, 256, {}};
    sprites.settings.push_back({"Outlines", {"Hide", "Show"}, 1});
    DebugView palette{"Palette", 256, 32, {}};
    views_ = {tiles, names, sprites, palette};
    cartridgeChanged();
}

void SmsDebugger::cartridgeChanged()
{
    regions_.clear();
    regionKinds_.clear();
    const auto add = [&](Region kind, const char* name, std::size_t size, bool writable) {
        regions_.push_back({name, static_cast<std::uint32_t>(size), writable});
        regionKinds_.push_back(kind);
    };
    add(CpuBus, "CPU bus", 0x10000, true);
    add(Ram, "RAM", static_cast<std::size_t>(sms_.ramMask()) + 1, true);
    add(Vram, "VRAM", 0x4000, true);
    if (sms_.vdp_.cramSize() > 0) // the TMS9918A has a fixed palette
        add(Cram, "CRAM (palette)", static_cast<std::size_t>(sms_.vdp_.cramSize()), true);
    add(Rom, "ROM", sms_.rom_.size(), false);
    if (!sms_.sg1000())
        add(CartRam, "Cartridge RAM", sms_.cartRam_.size(), true);
    else if (sms_.sgCartRam())
        add(CartRam, "Cartridge RAM ($8000)", 0x2000, true);
}

DebugControl& SmsDebugger::control() { return sms_.debug_; }

// --- registers ------------------------------------------------------------------------

std::vector<RegisterInfo> SmsDebugger::registers()
{
    const auto& cpu = sms_.cpu_;
    const auto decimal = [](RegisterInfo r) {
        r.hex = false;
        return r;
    };
    std::vector<RegisterInfo> r = {
        {"Z80", "A", 8, cpu.a, {}, true},
        {"Z80", "F", 8, cpu.f, "SZYHXPNC", true},
        {"Z80", "BC", 16, cpu.bc, {}, true},
        {"Z80", "DE", 16, cpu.de, {}, true},
        {"Z80", "HL", 16, cpu.hl, {}, true},
        {"Z80", "IX", 16, cpu.ix, {}, true},
        {"Z80", "IY", 16, cpu.iy, {}, true},
        {"Z80", "SP", 16, cpu.sp, {}, true},
        {"Z80", "PC", 16, cpu.pc, {}, true},
        {"Z80", "AF'", 16, cpu.af2, {}, true},
        {"Z80", "BC'", 16, cpu.bc2, {}, true},
        {"Z80", "DE'", 16, cpu.de2, {}, true},
        {"Z80", "HL'", 16, cpu.hl2, {}, true},
        {"Z80", "I", 8, cpu.i, {}, true},
        {"Z80", "R", 8, cpu.r, {}, true},
        decimal({"Z80", "IM", 8, cpu.im, {}, true}),
        decimal({"Z80", "IFF1", 1, cpu.iff1 ? 1u : 0u, {}, true}),
        decimal({"Z80", "IFF2", 1, cpu.iff2 ? 1u : 0u, {}, true}),
        {"Z80", "WZ", 16, cpu.wz, {}, false},
        decimal({"Z80", "Halted", 1, cpu.halted ? 1u : 0u, {}, false}),
        decimal({"Z80", "Cycles", 64, cpu.cycles, {}, false}),
    };
    if (!sms_.loaded_)
        return r;

    // The VDP registers must stay right after the 21 Z80 entries (see setRegister).
    const Vdp& vdp = sms_.vdp_;
    const bool tms = vdp.tms9918();
    for (int i = 0; i < vdp.registerCount(); ++i) {
        // Flag names, bit 7 first. TMS9918A register 1: 16K, Blank (display on), IE, M1, M2, -, Size, Mag.
        const char* flags = i == 0 ? (tms ? "------ME" : "VHLIS4M-") : i == 1 ? (tms ? "KBIMM-SZ" : "-BIMM-SZ") : "";
        r.push_back({"VDP", "R" + std::to_string(i), 8, vdp.registers()[static_cast<std::size_t>(i)], flags, true});
    }
    r.push_back({"VDP", "Status", 8, vdp.status(), "FOC-----", false});
    r.push_back({"VDP", "Address", 16, vdp.address(), {}, false});
    r.push_back(decimal({"VDP", "Code", 8, vdp.code(), {}, false}));
    if (!tms) {
        r.push_back({"VDP", "Line counter", 8, vdp.lineCounter(), {}, false});
        r.push_back(decimal({"VDP", "Line IRQ", 1, vdp.lineIrqPending() ? 1u : 0u, {}, false}));
    }
    r.push_back(decimal({"VDP", "Line", 16, static_cast<std::uint64_t>(vdp.line()), {}, false}));
    if (!tms) {
        r.push_back({"VDP", "V counter", 8, vdp.vCounter(), {}, false});
        r.push_back(decimal({"VDP", "Height", 16, static_cast<std::uint64_t>(vdp.activeHeight()), {}, false}));
    }

    switch (sms_.mapper_) {
    case SmsSystem::Mapper::None:
        r.push_back(decimal({"Cartridge", "RAM at $8000", 1, sms_.sgCartRam() ? 1u : 0u, {}, false}));
        break;
    case SmsSystem::Mapper::Sega:
    case SmsSystem::Mapper::Codemasters: {
        const bool sega = sms_.mapper_ == SmsSystem::Mapper::Sega;
        r.push_back(decimal({"Mapper", "Codemasters", 1, sega ? 0u : 1u, {}, false}));
        for (int i = 0; i < 3; ++i)
            r.push_back(decimal({"Mapper", "Slot " + std::to_string(i), 8, sms_.banks_[static_cast<std::size_t>(i)], {}, false}));
        if (sega)
            r.push_back({"Mapper", "RAM control", 8, sms_.ramControl_, {}, false});
        break;
    }
    }
    return r;
}

void SmsDebugger::setRegister(std::size_t index, std::uint64_t value)
{
    auto& cpu = sms_.cpu_;
    const auto byte = static_cast<std::uint8_t>(value);
    const auto word = static_cast<std::uint16_t>(value);
    switch (index) {
    case 0: cpu.a = byte; break;
    case 1: cpu.f = byte; break;
    case 2: cpu.bc = word; break;
    case 3: cpu.de = word; break;
    case 4: cpu.hl = word; break;
    case 5: cpu.ix = word; break;
    case 6: cpu.iy = word; break;
    case 7: cpu.sp = word; break;
    case 8:
        cpu.pc = word;
        cpu.halted = false;
        sms_.debug_.resetExecution();
        break;
    case 9: cpu.af2 = word; break;
    case 10: cpu.bc2 = word; break;
    case 11: cpu.de2 = word; break;
    case 12: cpu.hl2 = word; break;
    case 13: cpu.i = byte; break;
    case 14: cpu.r = byte; break;
    case 15: cpu.im = static_cast<std::uint8_t>(byte > 2 ? 2 : byte); break;
    case 16: cpu.iff1 = value != 0; break;
    case 17: cpu.iff2 = value != 0; break;
    default:
        // The VDP registers follow the 21 Z80 entries.
        if (index >= 21 && index < 21 + static_cast<std::size_t>(sms_.vdp_.registerCount()) && sms_.loaded_)
            sms_.vdp_.setRegister(static_cast<int>(index - 21), byte);
        break;
    }
}

std::uint32_t SmsDebugger::programCounter() { return sms_.cpu_.pc; }

// --- memory ---------------------------------------------------------------------------

std::uint8_t SmsDebugger::peek(int region, std::uint32_t address)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return 0;
    switch (regionKinds_[static_cast<std::size_t>(region)]) {
    case CpuBus: return sms_.peek(static_cast<std::uint16_t>(address));
    case Ram: return sms_.ram_[address];
    case Vram: return sms_.vdp_.vram()[address];
    case Cram: return sms_.vdp_.cram()[address];
    case Rom: return sms_.rom_[address];
    case CartRam: return sms_.cartRam_[address];
    default: return 0;
    }
}

void SmsDebugger::poke(int region, std::uint32_t address, std::uint8_t value)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return;
    switch (regionKinds_[static_cast<std::size_t>(region)]) {
    case CpuBus:
        // Only memory: the mapper registers at $FFFC-$FFFF are left alone.
        if (address >= 0xC000) {
            sms_.ram_[address & sms_.ramMask()] = value;
        } else if (address >= 0x8000 && sms_.sgCartRam()) {
            sms_.cartRam_[address & 0x1FFFu] = value;
        } else if (address >= 0x8000 && sms_.mapper_ == SmsSystem::Mapper::Sega && (sms_.ramControl_ & 0x08)) {
            sms_.cartRam_[((sms_.ramControl_ & 0x04) ? 0x4000u : 0u) + (address & 0x3FFFu)] = value;
        }
        break;
    case Ram: sms_.ram_[address] = value; break;
    case Vram: sms_.vdp_.vram()[address] = value; break;
    case Cram: sms_.vdp_.cram()[address] = value; break;
    case CartRam: sms_.cartRam_[address] = value; break;
    default: break;
    }
}

// --- code -----------------------------------------------------------------------------

Instruction SmsDebugger::disassemble(std::uint32_t address)
{
    std::array<std::uint8_t, 4> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = sms_.peek(static_cast<std::uint16_t>(address + i));
    const auto d = cpu::z80::disassemble(static_cast<std::uint16_t>(address), bytes);
    return {d.text, d.length, d.isCall};
}

void SmsDebugger::stepInstruction()
{
    if (!sms_.loaded_)
        return;
    if (!sms_.lineStarted_) {
        sms_.vdp_.beginLine(sms_.line_);
        sms_.lineStarted_ = true;
    }
    sms_.cpu_.setInt(sms_.vdp_.irq());
    sms_.cpu_.step();
    sms_.endLineIfDue();
    sms_.debug_.stepped(sms_.cpu_.pc);
}

// --- viewers --------------------------------------------------------------------------

int SmsDebugger::patternPixel(int pattern, int x, int y) const
{
    const auto& vram = sms_.vdp_.vram();
    const std::size_t base = static_cast<std::size_t>((pattern & 0x1FF) * 32 + y * 4);
    const int bit = 7 - x;
    return ((vram[base] >> bit) & 1) | (((vram[base + 1] >> bit) & 1) << 1) | (((vram[base + 2] >> bit) & 1) << 2) |
           (((vram[base + 3] >> bit) & 1) << 3);
}

std::uint16_t SmsDebugger::nameTableBase() const
{
    const auto& regs = sms_.vdp_.registers();
    if (sms_.vdp_.activeHeight() != 192)
        return static_cast<std::uint16_t>(((regs[2] & 0x0C) << 10) | 0x0700);
    return static_cast<std::uint16_t>((regs[2] & 0x0E) << 10);
}

int SmsDebugger::nameTableRows() const { return sms_.vdp_.activeHeight() == 192 ? 28 : 32; }

std::uint16_t SmsDebugger::satBase() const
{
    return static_cast<std::uint16_t>((sms_.vdp_.registers()[5] & 0x7E) << 7);
}

void SmsDebugger::renderView(int view, std::span<const int> settings, FrameBuffer& out)
{
    if (view < 0 || view >= static_cast<int>(views_.size()))
        return;
    const auto& v = views_[static_cast<std::size_t>(view)];
    if (out.width() != v.width || out.height() != v.height)
        out.resize(v.width, v.height);
    if (!sms_.loaded_) {
        out.fill(rgb(0, 0, 0));
        return;
    }
    const auto setting = [&](std::size_t i) { return i < settings.size() ? settings[i] : v.settings[i].defaultChoice; };
    if (tmsMode()) {
        switch (view) {
        case Tiles: renderTmsTiles(out); break;
        case NameTable: renderTmsNameTable(out); break;
        case Sprites: renderTmsSprites(setting(0) != 0, out); break;
        case Palette: renderPalette(out); break;
        default: break;
        }
        return;
    }
    switch (view) {
    case Tiles: renderTiles(setting(0), out); break;
    case NameTable: renderNameTable(setting(0) != 0, out); break;
    case Sprites: renderSprites(setting(0) != 0, out); break;
    case Palette: renderPalette(out); break;
    default: break;
    }
}

void SmsDebugger::renderTiles(int palette, FrameBuffer& out)
{
    std::array<Pixel, 16> colours = kGrays;
    if (palette < 2)
        for (int i = 0; i < 16; ++i)
            colours[static_cast<std::size_t>(i)] = sms_.vdp_.colour(palette * 16 + i);
    for (int pattern = 0; pattern < 512; ++pattern) {
        const int ox = (pattern % 16) * 8;
        const int oy = (pattern / 16) * 8;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                out.set(ox + x, oy + y, colours[static_cast<std::size_t>(patternPixel(pattern, x, y))]);
    }
}

void SmsDebugger::renderNameTable(bool window, FrameBuffer& out)
{
    out.fill(rgb(0, 0, 0));
    const auto& vram = sms_.vdp_.vram();
    std::array<Pixel, 32> palette;
    for (int i = 0; i < 32; ++i)
        palette[static_cast<std::size_t>(i)] = sms_.vdp_.colour(i);
    const std::uint16_t base = nameTableBase();
    for (int row = 0; row < nameTableRows(); ++row) {
        for (int col = 0; col < 32; ++col) {
            const std::size_t address = (base + (row * 32 + col) * 2) & 0x3FFF;
            const int entry = vram[address] | (vram[(address + 1) & 0x3FFF] << 8);
            const int offset = (entry & 0x0800) ? 16 : 0;
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    const int px = (entry & 0x0200) ? 7 - x : x;
                    const int py = (entry & 0x0400) ? 7 - y : y;
                    out.set(col * 8 + x, row * 8 + y,
                            palette[static_cast<std::size_t>(offset + patternPixel(entry & 0x1FF, px, py))]);
                }
            }
        }
    }
    if (!window)
        return;
    const auto& regs = sms_.vdp_.registers();
    const int x0 = (256 - regs[8]) & 0xFF;
    const int y0 = regs[9];
    const int height = sms_.vdp_.activeHeight();
    if (sms_.gameGear())
        drawRect(out, x0 + 48, y0 + (height - 144) / 2, 160, 144, kWindowColour);
    else
        drawRect(out, x0, y0, 256, height, kWindowColour);
}

void SmsDebugger::renderSprites(bool outlines, FrameBuffer& out)
{
    out.fill(kSpriteBackground);
    const auto& vram = sms_.vdp_.vram();
    const auto& regs = sms_.vdp_.registers();
    std::array<Pixel, 16> palette;
    for (int i = 0; i < 16; ++i)
        palette[static_cast<std::size_t>(i)] = sms_.vdp_.colour(16 + i);
    const std::uint16_t sat = satBase();
    const bool tall = (regs[1] & 0x02) != 0;
    const int zoom = regs[1] & 0x01;
    const bool endMarker = sms_.vdp_.activeHeight() == 192;
    // Draw back to front so that earlier sprites end up in front.
    int count = 64;
    if (endMarker)
        for (int i = 0; i < 64; ++i)
            if (vram[sat + static_cast<std::size_t>(i)] == 0xD0) {
                count = i;
                break;
            }
    for (int i = count - 1; i >= 0; --i) {
        const int y = (vram[sat + static_cast<std::size_t>(i)] + 1) & 0xFF;
        int x = vram[sat + 0x80 + static_cast<std::size_t>(i) * 2];
        if (regs[0] & 0x08)
            x -= 8;
        int tile = vram[sat + 0x81 + static_cast<std::size_t>(i) * 2] | ((regs[6] & 0x04) ? 0x100 : 0);
        if (tall)
            tile &= ~1;
        const int h = (tall ? 16 : 8) << zoom;
        const int w = 8 << zoom;
        for (int sy = 0; sy < h; ++sy) {
            const int row = sy >> zoom;
            for (int sx = 0; sx < w; ++sx) {
                const int c = patternPixel(tile + (row >> 3), sx >> zoom, row & 7);
                const int px = x + sx, py = (y + sy) & 0xFF;
                if (c && px >= 0 && px < 256)
                    out.set(px, py, palette[static_cast<std::size_t>(c)]);
            }
        }
        if (outlines)
            drawRect(out, x, y, w, h, rgb(0x80, 0x80, 0x90));
    }
}

void SmsDebugger::renderPalette(FrameBuffer& out)
{
    for (int i = 0; i < 32; ++i) {
        const Pixel c = sms_.vdp_.colour(i);
        const int ox = (i % 16) * 16, oy = (i / 16) * 16;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                out.set(ox + x, oy + y, c);
    }
}

int SmsDebugger::spriteAt(int x, int y) const
{
    const auto& vram = sms_.vdp_.vram();
    const auto& regs = sms_.vdp_.registers();
    const std::uint16_t sat = satBase();
    const int h = ((regs[1] & 0x02) ? 16 : 8) << (regs[1] & 1);
    const int w = 8 << (regs[1] & 1);
    for (int i = 0; i < 64; ++i) {
        const int sy = vram[sat + static_cast<std::size_t>(i)];
        if (sy == 0xD0 && sms_.vdp_.activeHeight() == 192)
            break;
        int sx = vram[sat + 0x80 + static_cast<std::size_t>(i) * 2];
        if (regs[0] & 0x08)
            sx -= 8;
        if (x >= sx && x < sx + w && ((y - sy - 1) & 0xFF) < h)
            return i;
    }
    return -1;
}

std::string SmsDebugger::describeView(int view, std::span<const int>, int x, int y)
{
    if (!sms_.loaded_)
        return {};
    if (tmsMode())
        return describeTms(view, x, y);
    switch (view) {
    case Tiles: {
        const int pattern = (y / 8) * 16 + x / 8;
        return "Tile " + hex(static_cast<unsigned>(pattern), 3) + "\nVRAM " + hex(static_cast<unsigned>(pattern * 32), 4);
    }
    case NameTable: {
        const int col = x / 8, row = y / 8;
        if (row >= nameTableRows())
            return {};
        const auto& vram = sms_.vdp_.vram();
        const unsigned address = (nameTableBase() + (row * 32 + col) * 2) & 0x3FFFu;
        const unsigned entry = vram[address] | (vram[(address + 1) & 0x3FFF] << 8);
        std::string s = "Column " + std::to_string(col) + ", row " + std::to_string(row) + "\nVRAM " + hex(address, 4) +
                        " = " + hex(entry, 4) + "\nTile " + hex(entry & 0x1FF, 3) + ", palette " +
                        std::to_string((entry >> 11) & 1);
        if (entry & 0x0200)
            s += ", H flip";
        if (entry & 0x0400)
            s += ", V flip";
        if (entry & 0x1000)
            s += ", in front of sprites";
        return s;
    }
    case Sprites: {
        const int i = spriteAt(x, y);
        if (i < 0)
            return "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
        const auto& vram = sms_.vdp_.vram();
        const std::uint16_t sat = satBase();
        return "Sprite " + std::to_string(i) + "\nX " + std::to_string(vram[sat + 0x80 + static_cast<std::size_t>(i) * 2]) +
               ", Y " + std::to_string(vram[sat + static_cast<std::size_t>(i)]) + "\nTile " +
               hex(vram[sat + 0x81 + static_cast<std::size_t>(i) * 2], 2);
    }
    case Palette: {
        const int i = (y / 16) * 16 + x / 16;
        if (i < 0 || i >= 32)
            return {};
        const auto& cram = sms_.vdp_.cram();
        const std::string value = sms_.gameGear()
                                      ? hex(static_cast<unsigned>(cram[static_cast<std::size_t>(i * 2)] |
                                                                  (cram[static_cast<std::size_t>(i * 2 + 1)] << 8)),
                                            3)
                                      : hex(cram[static_cast<std::size_t>(i)], 2);
        return std::string(i < 16 ? "Background" : "Sprite") + " colour " + std::to_string(i % 16) + "\nCRAM " + value;
    }
    default: return {};
    }
}

// --- TMS9918 modes -----------------------------------------------------------------------
// Graphic I / II, Text and Multicolor: 1 bit per pixel patterns, colours from a colour table
// (or register 7), 32 sprites of 4 bytes, the fixed 16-colour palette, and no scrolling.

bool SmsDebugger::tmsMode() const { return !sms_.vdp_.mode4(); }

namespace {

// Pattern tables as the screen uses them: register 4 (background) and register 6 (sprites).
// In Graphic II, register 4 bit 2 selects the half of VRAM holding the three pattern tables.
int tmsBackgroundPatterns(const std::array<std::uint8_t, 16>& regs)
{
    return (regs[0] & 0x02) ? (regs[4] & 0x04) << 11 : (regs[4] & 0x07) << 11;
}
int tmsSpritePatterns(const std::array<std::uint8_t, 16>& regs) { return (regs[6] & 0x07) << 11; }
int tmsSat(const std::array<std::uint8_t, 16>& regs) { return (regs[5] & 0x7F) << 7; }

} // namespace

void SmsDebugger::renderTmsTiles(FrameBuffer& out)
{
    // Top half: the first 256 background patterns; bottom half: the 256 sprite patterns.
    const auto& vram = sms_.vdp_.vram();
    const auto& regs = sms_.vdp_.registers();
    const Pixel on = rgb(0xFF, 0xFF, 0xFF), off = rgb(0x20, 0x20, 0x28);
    for (int cell = 0; cell < 512; ++cell) {
        const int base = cell < 256 ? tmsBackgroundPatterns(regs) : tmsSpritePatterns(regs);
        const int ox = (cell % 16) * 8, oy = (cell / 16) * 8;
        for (int y = 0; y < 8; ++y) {
            const int bits = vram[static_cast<std::size_t>((base + (cell & 0xFF) * 8 + y) & 0x3FFF)];
            for (int x = 0; x < 8; ++x)
                out.set(ox + x, oy + y, (bits & (0x80 >> x)) ? on : off);
        }
    }
}

void SmsDebugger::renderTmsNameTable(FrameBuffer& out)
{
    // The background exactly as displayed (the TMS9918 modes cannot scroll).
    out.fill(rgb(0, 0, 0));
    const Vdp& vdp = sms_.vdp_;
    const int backdrop = vdp.registers()[7] & 0x0F;
    std::array<std::uint8_t, Vdp::kWidth> colours{};
    for (int line = 0; line < 192; ++line) {
        vdp.tmsBackground(line, colours);
        for (int x = 0; x < Vdp::kWidth; ++x) {
            const int c = colours[static_cast<std::size_t>(x)];
            out.set(x, line, vdp.colour(c ? c : backdrop));
        }
    }
}

void SmsDebugger::renderTmsSprites(bool outlines, FrameBuffer& out)
{
    out.fill(kSpriteBackground);
    const Vdp& vdp = sms_.vdp_;
    const auto& vram = vdp.vram();
    const auto& regs = vdp.registers();
    const int sat = tmsSat(regs);
    const int patterns = tmsSpritePatterns(regs);
    const int size = (regs[1] & 0x02) ? 16 : 8;
    const int mag = regs[1] & 0x01;
    int count = 32;
    for (int i = 0; i < 32; ++i)
        if (vram[static_cast<std::size_t>((sat + i * 4) & 0x3FFF)] == 0xD0) {
            count = i;
            break;
        }
    for (int i = count - 1; i >= 0; --i) { // back to front
        const int base = sat + i * 4;
        const int y = (vram[static_cast<std::size_t>(base & 0x3FFF)] + 1) & 0xFF;
        int x = vram[static_cast<std::size_t>((base + 1) & 0x3FFF)];
        int pattern = vram[static_cast<std::size_t>((base + 2) & 0x3FFF)];
        const int attr = vram[static_cast<std::size_t>((base + 3) & 0x3FFF)];
        if (attr & 0x80)
            x -= 32;
        if (size == 16)
            pattern &= 0xFC;
        const Pixel colour = vdp.colour(attr & 0x0F);
        for (int row = 0; row < (size << mag); ++row) {
            const int r = row >> mag;
            for (int col = 0; col < (size << mag); ++col) {
                const int px = col >> mag;
                const int address = patterns + pattern * 8 + r + (px >= 8 ? 16 : 0);
                const int px2 = x + col, py = (y + row) & 0xFF;
                if ((attr & 0x0F) && (vram[static_cast<std::size_t>(address & 0x3FFF)] & (0x80 >> (px & 7))) &&
                    px2 >= 0 && px2 < 256)
                    out.set(px2, py, colour);
            }
        }
        if (outlines)
            drawRect(out, x, y, size << mag, size << mag, rgb(0x80, 0x80, 0x90));
    }
}

int SmsDebugger::tmsSpriteAt(int x, int y) const
{
    const auto& vram = sms_.vdp_.vram();
    const auto& regs = sms_.vdp_.registers();
    const int sat = tmsSat(regs);
    const int extent = ((regs[1] & 0x02) ? 16 : 8) << (regs[1] & 1);
    for (int i = 0; i < 32; ++i) {
        const int base = sat + i * 4;
        const int sy = vram[static_cast<std::size_t>(base & 0x3FFF)];
        if (sy == 0xD0)
            break;
        int sx = vram[static_cast<std::size_t>((base + 1) & 0x3FFF)];
        if (vram[static_cast<std::size_t>((base + 3) & 0x3FFF)] & 0x80)
            sx -= 32;
        if (x >= sx && x < sx + extent && ((y - sy - 1) & 0xFF) < extent)
            return i;
    }
    return -1;
}

std::string SmsDebugger::describeTms(int view, int x, int y)
{
    const Vdp& vdp = sms_.vdp_;
    const auto& vram = vdp.vram();
    const auto& regs = vdp.registers();
    switch (view) {
    case Tiles: {
        const int cell = (y / 8) * 16 + x / 8;
        const bool sprite = cell >= 256;
        const int base = sprite ? tmsSpritePatterns(regs) : tmsBackgroundPatterns(regs);
        return std::string(sprite ? "Sprite" : "Background") + " pattern " + hex(static_cast<unsigned>(cell & 0xFF), 2) +
               "\nVRAM " + hex(static_cast<unsigned>((base + (cell & 0xFF) * 8) & 0x3FFF), 4);
    }
    case NameTable: {
        if (y >= 192)
            return {};
        const int nameBase = (regs[2] & 0x0F) << 10;
        int col = x / 8, columns = 32;
        if (vdp.textMode()) {
            if (x < 8 || x >= 248)
                return "Border";
            col = (x - 8) / 6;
            columns = 40;
        }
        const int row = y / 8;
        const unsigned address = static_cast<unsigned>((nameBase + row * columns + col) & 0x3FFF);
        return "Column " + std::to_string(col) + ", row " + std::to_string(row) + "\nVRAM " + hex(address, 4) +
               " = pattern " + hex(vram[address], 2);
    }
    case Sprites: {
        const int i = tmsSpriteAt(x, y);
        if (i < 0)
            return "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
        const int base = tmsSat(regs) + i * 4;
        const auto at = [&](int offset) { return vram[static_cast<std::size_t>((base + offset) & 0x3FFF)]; };
        return "Sprite " + std::to_string(i) + "\nX " + std::to_string(at(1)) + ", Y " + std::to_string(at(0)) +
               "\nPattern " + hex(at(2), 2) + ", colour " + std::to_string(at(3) & 0x0F) +
               ((at(3) & 0x80) ? ", early clock" : "");
    }
    case Palette: {
        const int i = (y / 16) * 16 + x / 16;
        if (i < 0 || i >= 32)
            return {};
        return "TMS9918 colour " + std::to_string(i & 15) + (i % 16 == 0 ? " (transparent)" : "");
    }
    default: return {};
    }
}

} // namespace emu::systems::sms
