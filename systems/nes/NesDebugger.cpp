#include "NesDebugger.h"

#include "NesSystem.h"
#include "Palette.h"

#include "emu/cpu/Mos6502Disassembler.h"

#include <array>
#include <cstdio>

namespace emu::systems::nes {

namespace {

std::string hex(unsigned value, int digits)
{
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "$%0*X", digits, value);
    return buffer;
}

constexpr std::array<Pixel, 4> kGrays = {rgb(0, 0, 0), rgb(0x55, 0x55, 0x55), rgb(0xAA, 0xAA, 0xAA),
                                         rgb(0xFF, 0xFF, 0xFF)};
constexpr Pixel kSpriteBackground = rgb(0x30, 0x30, 0x38);

void drawRect(FrameBuffer& out, int x0, int y0, int w, int h, Pixel colour)
{
    // Wraps around the edges (used for the scroll window over the nametables).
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

NesDebugger::NesDebugger(NesSystem& nes) : nes_(nes)
{
    DebugView patterns{"Pattern tables", 256, 128, {}};
    patterns.settings.push_back({"Palette",
                                 {"Background 0", "Background 1", "Background 2", "Background 3", "Sprite 0",
                                  "Sprite 1", "Sprite 2", "Sprite 3", "Grayscale"},
                                 0});
    DebugView nametables{"Nametables", 512, 480, {}};
    nametables.settings.push_back({"Scroll window", {"Hide", "Show"}, 1});
    DebugView sprites{"Sprites", 256, 240, {}};
    sprites.settings.push_back({"Outlines", {"Hide", "Show"}, 1});
    DebugView palette{"Palette", 256, 32, {}};
    views_ = {patterns, nametables, sprites, palette};
    cartridgeChanged();
}

void NesDebugger::cartridgeChanged()
{
    regions_.clear();
    regionIds_.clear();
    const auto add = [&](Region id, std::string name, std::size_t size, bool writable) {
        regions_.push_back({std::move(name), static_cast<std::uint32_t>(size), writable});
        regionIds_.push_back(id);
    };
    add(CpuBus, "CPU bus", 0x10000, true);
    add(InternalRam, "Internal RAM", 0x800, true);
    if (!nes_.mapper_)
        return;
    add(PpuBus, "PPU bus", 0x4000, true);
    add(NametableRam, "Nametable RAM", 0x1000, true);
    add(Oam, "OAM (sprites)", 256, true);
    add(PaletteRam, "Palette RAM", 32, true);
    add(PrgRom, "PRG ROM", nes_.mapper_->prgRom().size(), false);
    const bool chrRam = nes_.mapper_->chrIsRam();
    add(Chr, chrRam ? "CHR RAM" : "CHR ROM", nes_.mapper_->chrMemory().size(), chrRam);
    if (!nes_.mapper_->prgRam().empty())
        add(PrgRam, "PRG RAM", nes_.mapper_->prgRam().size(), true);
}

DebugControl& NesDebugger::control() { return nes_.debug_; }

// --- registers ------------------------------------------------------------------------

std::vector<RegisterInfo> NesDebugger::registers()
{
    const auto& cpu = nes_.cpu_;
    std::vector<RegisterInfo> r = {
        {"CPU", "A", 8, cpu.a, {}, true},
        {"CPU", "X", 8, cpu.x, {}, true},
        {"CPU", "Y", 8, cpu.y, {}, true},
        {"CPU", "S", 8, cpu.s, {}, true},
        {"CPU", "PC", 16, cpu.pc, {}, true},
        {"CPU", "P", 8, cpu.p, "NV-BDIZC", true},
    };
    RegisterInfo cycles{"CPU", "Cycles", 64, nes_.cycles_, {}, false};
    cycles.hex = false;
    r.push_back(cycles);

    if (nes_.mapper_) {
        const auto ppu = nes_.ppu_.registers();
        r.push_back({"PPU", "CTRL", 8, ppu.ctrl, "VPHBSINN", false});
        r.push_back({"PPU", "MASK", 8, ppu.mask, "BGRsbMmG", false});
        r.push_back({"PPU", "STATUS", 8, ppu.status, "VSO-----", false});
        r.push_back({"PPU", "OAMADDR", 8, ppu.oamAddr, {}, false});
        r.push_back({"PPU", "v", 16, ppu.v, {}, false});
        r.push_back({"PPU", "t", 16, ppu.t, {}, false});
        r.push_back({"PPU", "x", 8, ppu.fineX, {}, false});
        r.push_back({"PPU", "w", 8, ppu.w ? 1u : 0u, {}, false});
        RegisterInfo line{"PPU", "Scanline", 16, static_cast<std::uint64_t>(nes_.ppu_.scanline()), {}, false};
        line.hex = false;
        RegisterInfo dot{"PPU", "Dot", 16, static_cast<std::uint64_t>(nes_.ppu_.dot()), {}, false};
        dot.hex = false;
        RegisterInfo frame{"PPU", "Frame", 64, nes_.ppu_.frame(), {}, false};
        frame.hex = false;
        r.push_back(line);
        r.push_back(dot);
        r.push_back(frame);
        RegisterInfo mapper{"Cartridge", "Mapper", 16, static_cast<std::uint64_t>(nes_.mapper_->number()), {}, false};
        mapper.hex = false;
        r.push_back(mapper);
    }
    return r;
}

void NesDebugger::setRegister(std::size_t index, std::uint64_t value)
{
    auto& cpu = nes_.cpu_;
    const auto byte = static_cast<std::uint8_t>(value);
    switch (index) {
    case 0: cpu.a = byte; break;
    case 1: cpu.x = byte; break;
    case 2: cpu.y = byte; break;
    case 3: cpu.s = byte; break;
    case 4:
        cpu.pc = static_cast<std::uint16_t>(value);
        nes_.debug_.resetExecution();
        break;
    case 5: cpu.p = static_cast<std::uint8_t>(byte | 0x20); break; // bit 5 always reads as 1
    default: break;
    }
}

std::uint32_t NesDebugger::programCounter() { return nes_.cpu_.pc; }

// --- memory ---------------------------------------------------------------------------

std::uint8_t NesDebugger::peek(int region, std::uint32_t address)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return 0;
    switch (regionIds_[static_cast<std::size_t>(region)]) {
    case CpuBus: return nes_.mapper_ ? nes_.peek(static_cast<std::uint16_t>(address)) : 0;
    case InternalRam: return nes_.ram_[address];
    case PpuBus: return nes_.ppu_.peekMemory(static_cast<std::uint16_t>(address));
    case NametableRam: return nes_.ppu_.nametableRam()[address];
    case Oam: return nes_.ppu_.oam()[address];
    case PaletteRam: return nes_.ppu_.paletteRam()[address];
    case PrgRom: return nes_.mapper_->prgRom()[address];
    case Chr: return nes_.mapper_->chrMemory()[address];
    case PrgRam: return nes_.mapper_->prgRam()[address];
    default: return 0;
    }
}

void NesDebugger::poke(int region, std::uint32_t address, std::uint8_t value)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return;
    switch (regionIds_[static_cast<std::size_t>(region)]) {
    case CpuBus:
        // Only memory: writes to I/O registers or mapper registers would have side effects.
        if (address < 0x2000) {
            nes_.ram_[address & 0x7FF] = value;
        } else if (address >= 0x6000 && address < 0x8000 && nes_.mapper_) {
            auto ram = nes_.mapper_->prgRam();
            if (!ram.empty())
                ram[(address - 0x6000) % ram.size()] = value;
        }
        break;
    case InternalRam: nes_.ram_[address] = value; break;
    case PpuBus: nes_.ppu_.pokeMemory(static_cast<std::uint16_t>(address), value); break;
    case NametableRam: nes_.ppu_.nametableRam()[address] = value; break;
    case Oam: nes_.ppu_.oam()[address] = value; break;
    case PaletteRam: nes_.ppu_.paletteRam()[address] = value & 0x3F; break;
    case Chr:
        if (nes_.mapper_->chrIsRam())
            nes_.mapper_->chrMemory()[address] = value;
        break;
    case PrgRam: nes_.mapper_->prgRam()[address] = value; break;
    default: break;
    }
}

// --- code -----------------------------------------------------------------------------

Instruction NesDebugger::disassemble(std::uint32_t address)
{
    std::array<std::uint8_t, 3> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = peek(CpuBus, (address + static_cast<std::uint32_t>(i)) & 0xFFFF);
    const auto d = cpu::m6502::disassemble(static_cast<std::uint16_t>(address), bytes);
    return {d.text, d.length, d.isCall};
}

void NesDebugger::stepInstruction()
{
    if (!nes_.mapper_)
        return;
    nes_.cpu_.step();
    // Show the partly drawn picture. If the step completed a frame, the next runFrame()
    // starts a new one.
    if (nes_.ppu_.frameReady())
        nes_.ppu_.clearFrameReady();
    nes_.renderFrame();
    nes_.debug_.stepped(nes_.cpu_.pc);
}

// --- viewers --------------------------------------------------------------------------

Pixel NesDebugger::colour(std::uint8_t paletteIndex)
{
    return ntscPalette()[nes_.ppu_.peekMemory(static_cast<std::uint16_t>(0x3F00 + (paletteIndex & 0x1F))) & 0x3F];
}

std::array<Pixel, 32> NesDebugger::colours()
{
    std::array<Pixel, 32> c{};
    for (std::size_t i = 0; i < c.size(); ++i)
        c[i] = colour(static_cast<std::uint8_t>(i));
    return c;
}

std::array<std::uint8_t, 8> NesDebugger::tileRow(std::uint16_t patternBase, std::uint8_t tile, int y)
{
    const auto address = static_cast<std::uint16_t>(patternBase + tile * 16 + y);
    const std::uint8_t lo = nes_.ppu_.peekMemory(address);
    const std::uint8_t hi = nes_.ppu_.peekMemory(static_cast<std::uint16_t>(address + 8));
    std::array<std::uint8_t, 8> row{};
    for (int x = 0; x < 8; ++x) {
        const int bit = 7 - x;
        row[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
    }
    return row;
}

void NesDebugger::renderView(int view, std::span<const int> settings, FrameBuffer& out)
{
    if (view < 0 || view >= static_cast<int>(views_.size()))
        return;
    const auto& v = views_[static_cast<std::size_t>(view)];
    if (out.width() != v.width || out.height() != v.height)
        out.resize(v.width, v.height);
    if (!nes_.mapper_) {
        out.fill(rgb(0, 0, 0));
        return;
    }
    const auto setting = [&](std::size_t i) {
        return i < settings.size() ? settings[i] : v.settings[i].defaultChoice;
    };
    switch (view) {
    case PatternTables: renderPatternTables(setting(0), out); break;
    case Nametables: renderNametables(setting(0) != 0, out); break;
    case Sprites: renderSprites(setting(0) != 0, out); break;
    case Palette: renderPalette(out); break;
    default: break;
    }
}

void NesDebugger::renderPatternTables(int palette, FrameBuffer& out)
{
    const auto pal = colours();
    for (int table = 0; table < 2; ++table) {
        for (int tile = 0; tile < 256; ++tile) {
            const int ox = table * 128 + (tile % 16) * 8;
            const int oy = (tile / 16) * 8;
            for (int y = 0; y < 8; ++y) {
                const auto row = tileRow(static_cast<std::uint16_t>(table * 0x1000), static_cast<std::uint8_t>(tile), y);
                for (int x = 0; x < 8; ++x) {
                    const std::uint8_t c = row[static_cast<std::size_t>(x)];
                    out.set(ox + x, oy + y, palette >= 8 ? kGrays[c] : pal[c ? static_cast<std::size_t>(palette * 4 + c) : 0]);
                }
            }
        }
    }
}

void NesDebugger::renderNametables(bool overlay, FrameBuffer& out)
{
    const auto regs = nes_.ppu_.registers();
    const auto patternBase = static_cast<std::uint16_t>((regs.ctrl & 0x10) ? 0x1000 : 0x0000);
    const auto colours = this->colours();
    for (int nt = 0; nt < 4; ++nt) {
        const auto base = static_cast<std::uint16_t>(0x2000 + nt * 0x400);
        const int ox = (nt & 1) * 256;
        const int oy = (nt >> 1) * 240;
        for (int row = 0; row < 30; ++row) {
            for (int col = 0; col < 32; ++col) {
                const std::uint8_t tile = nes_.ppu_.peekMemory(static_cast<std::uint16_t>(base + row * 32 + col));
                const std::uint8_t attr =
                    nes_.ppu_.peekMemory(static_cast<std::uint16_t>(base + 0x3C0 + (row / 4) * 8 + col / 4));
                const int shift = ((row % 4) / 2) * 4 + ((col % 4) / 2) * 2;
                const int pal = (attr >> shift) & 3;
                for (int y = 0; y < 8; ++y) {
                    const auto bits = tileRow(patternBase, tile, y);
                    for (int x = 0; x < 8; ++x) {
                        const std::uint8_t c = bits[static_cast<std::size_t>(x)];
                        out.set(ox + col * 8 + x, oy + row * 8 + y, colours[c ? static_cast<std::size_t>(pal * 4 + c) : 0]);
                    }
                }
            }
        }
    }
    if (overlay) {
        // The scroll position the next frame starts with (loopy t + fine x).
        const int scrollX = ((regs.t >> 10) & 1) * 256 + (regs.t & 31) * 8 + regs.fineX;
        const int scrollY = ((regs.t >> 11) & 1) * 240 + ((regs.t >> 5) & 31) * 8 + ((regs.t >> 12) & 7);
        drawRect(out, scrollX, scrollY, 256, 240, rgb(0xFF, 0x40, 0x40));
        drawRect(out, scrollX + 1, scrollY + 1, 254, 238, rgb(0xFF, 0xFF, 0xFF));
    }
}

void NesDebugger::renderSprites(bool outlines, FrameBuffer& out)
{
    out.fill(kSpriteBackground);
    const auto pal = colours();
    const auto regs = nes_.ppu_.registers();
    const bool tall = regs.ctrl & 0x20;
    const auto& oam = nes_.ppu_.oam();
    // Lower-numbered sprites have priority: draw them last.
    for (int i = 63; i >= 0; --i) {
        const std::uint8_t sy = oam[static_cast<std::size_t>(i * 4)];
        const std::uint8_t tile = oam[static_cast<std::size_t>(i * 4 + 1)];
        const std::uint8_t attr = oam[static_cast<std::size_t>(i * 4 + 2)];
        const std::uint8_t sx = oam[static_cast<std::size_t>(i * 4 + 3)];
        const int height = tall ? 16 : 8;
        for (int y = 0; y < height; ++y) {
            const int py = sy + 1 + y; // sprites appear one line below their Y coordinate
            if (py >= 240)
                break;
            const int row = (attr & 0x80) ? height - 1 - y : y;
            std::uint16_t base;
            std::uint8_t t;
            if (tall) {
                base = static_cast<std::uint16_t>((tile & 1) ? 0x1000 : 0x0000);
                t = static_cast<std::uint8_t>((tile & 0xFE) + (row >= 8 ? 1 : 0));
            } else {
                base = static_cast<std::uint16_t>((regs.ctrl & 0x08) ? 0x1000 : 0x0000);
                t = tile;
            }
            const auto bits = tileRow(base, t, row & 7);
            for (int x = 0; x < 8; ++x) {
                const int px = sx + x;
                if (px >= 256)
                    break;
                const std::uint8_t c = bits[static_cast<std::size_t>((attr & 0x40) ? 7 - x : x)];
                if (c)
                    out.set(px, py, pal[static_cast<std::size_t>(0x10 + (attr & 3) * 4 + c)]);
            }
        }
        if (outlines && sy < 239) {
            const int w = std::min(8, 256 - sx);
            const int h = std::min(height, 239 - sy);
            const Pixel edge = rgb(0x70, 0x70, 0x80);
            for (int x = 0; x < w; ++x) {
                if (out.row(sy + 1)[sx + x] == kSpriteBackground)
                    out.set(sx + x, sy + 1, edge);
                if (out.row(sy + h)[sx + x] == kSpriteBackground)
                    out.set(sx + x, sy + h, edge);
            }
            for (int y = 1; y <= h; ++y) {
                if (out.row(sy + y)[sx] == kSpriteBackground)
                    out.set(sx, sy + y, edge);
                if (out.row(sy + y)[sx + w - 1] == kSpriteBackground)
                    out.set(sx + w - 1, sy + y, edge);
            }
        }
    }
}

void NesDebugger::renderPalette(FrameBuffer& out)
{
    for (int i = 0; i < 32; ++i) {
        const Pixel p = colour(static_cast<std::uint8_t>(i));
        const int ox = (i % 16) * 16;
        const int oy = (i / 16) * 16;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                out.set(ox + x, oy + y, p);
    }
}

int NesDebugger::spriteAt(int x, int y)
{
    const bool tall = nes_.ppu_.registers().ctrl & 0x20;
    const auto& oam = nes_.ppu_.oam();
    for (int i = 0; i < 64; ++i) {
        const int sy = oam[static_cast<std::size_t>(i * 4)] + 1;
        const int sx = oam[static_cast<std::size_t>(i * 4 + 3)];
        if (x >= sx && x < sx + 8 && y >= sy && y < sy + (tall ? 16 : 8))
            return i;
    }
    return -1;
}

std::string NesDebugger::describeView(int view, std::span<const int>, int x, int y)
{
    if (!nes_.mapper_ || x < 0 || y < 0)
        return {};
    switch (view) {
    case PatternTables: {
        if (x >= 256 || y >= 128)
            return {};
        const int table = x / 128;
        const int tile = (y / 8) * 16 + (x % 128) / 8;
        return "Tile " + hex(static_cast<unsigned>(tile), 2) + " in pattern table " + hex(table * 0x1000u, 4) +
               "\nPPU address " + hex(static_cast<unsigned>(table * 0x1000 + tile * 16), 4);
    }
    case Nametables: {
        if (x >= 512 || y >= 480)
            return {};
        const int nt = (y / 240) * 2 + x / 256;
        const int col = (x % 256) / 8;
        const int row = (y % 240) / 8;
        const auto address = static_cast<std::uint16_t>(0x2000 + nt * 0x400 + row * 32 + col);
        const std::uint8_t tile = nes_.ppu_.peekMemory(address);
        const std::uint8_t attr =
            nes_.ppu_.peekMemory(static_cast<std::uint16_t>(0x2000 + nt * 0x400 + 0x3C0 + (row / 4) * 8 + col / 4));
        const int pal = (attr >> (((row % 4) / 2) * 4 + ((col % 4) / 2) * 2)) & 3;
        return "Nametable " + hex(0x2000u + static_cast<unsigned>(nt) * 0x400u, 4) + "  column " + std::to_string(col) +
               ", row " + std::to_string(row) + "\nAddress " + hex(address, 4) + "  tile " + hex(tile, 2) + "  palette " +
               std::to_string(pal);
    }
    case Sprites: {
        const int i = spriteAt(x, y);
        if (i < 0)
            return {};
        const auto& oam = nes_.ppu_.oam();
        const std::uint8_t attr = oam[static_cast<std::size_t>(i * 4 + 2)];
        std::string text = "Sprite " + std::to_string(i) + " (OAM " + hex(static_cast<unsigned>(i * 4), 2) + ")\n";
        text += "X " + std::to_string(oam[static_cast<std::size_t>(i * 4 + 3)]) + "  Y " +
                std::to_string(oam[static_cast<std::size_t>(i * 4)]) + "  tile " +
                hex(oam[static_cast<std::size_t>(i * 4 + 1)], 2) + "\nattributes " + hex(attr, 2) + ": palette " +
                std::to_string(4 + (attr & 3));
        if (attr & 0x40)
            text += ", flip H";
        if (attr & 0x80)
            text += ", flip V";
        if (attr & 0x20)
            text += ", behind background";
        return text;
    }
    case Palette: {
        if (x >= 256 || y >= 32)
            return {};
        const int i = (y / 16) * 16 + x / 16;
        const std::uint8_t value = nes_.ppu_.peekMemory(static_cast<std::uint16_t>(0x3F00 + i));
        return hex(0x3F00u + static_cast<unsigned>(i), 4) + " = " + hex(value, 2) + "\n" +
               (i < 16 ? "background" : "sprite") + " palette " + std::to_string((i % 16) / 4) + ", colour " +
               std::to_string(i % 4);
    }
    default: return {};
    }
}

} // namespace emu::systems::nes
