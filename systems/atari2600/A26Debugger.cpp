#include "A26Debugger.h"

#include "Atari2600System.h"

#include "emu/cpu/Mos6502Disassembler.h"

#include <array>
#include <cstdio>

namespace emu::systems::atari2600 {

namespace {

std::string hex(unsigned value, int digits)
{
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "$%0*X", digits, value);
    return buffer;
}

constexpr int kRowHeight = 12;
constexpr int kObjectRows = 6; // playfield, P0, P1, M0, M1, ball
constexpr int kCellW = 16, kCellH = 12;
constexpr Pixel kBackground = rgb(0x20, 0x20, 0x28);
constexpr Pixel kOutline = rgb(0x60, 0x60, 0x70);

// Write registers used by the viewers.
enum : std::uint8_t {
    NUSIZ0 = 0x04, COLUP0 = 0x06, COLUPF = 0x08, COLUBK = 0x09, CTRLPF = 0x0A, REFP0 = 0x0B, PF0 = 0x0D,
    PF1 = 0x0E, PF2 = 0x0F, GRP0 = 0x1B, ENAM0 = 0x1D, ENABL = 0x1F, HMP0 = 0x20, HMM0 = 0x22, HMBL = 0x24,
};

// Horizontal offsets of the copies selected by NUSIZ bits 0-2.
std::vector<int> copies(std::uint8_t nusiz)
{
    switch (nusiz & 7) {
    case 1: return {0, 16};
    case 2: return {0, 32};
    case 3: return {0, 16, 32};
    case 4: return {0, 64};
    case 6: return {0, 32, 64};
    default: return {0};
    }
}

const char* const kRowNames[kObjectRows] = {"Playfield", "Player 0", "Player 1", "Missile 0", "Missile 1", "Ball"};

} // namespace

A26Debugger::A26Debugger(Atari2600System& sys) : sys_(sys)
{
    DebugView objects{"Objects", Tia::kWidth, kObjectRows * kRowHeight, {}};
    DebugView palette{"Palette", 8 * kCellW, 16 * kCellH, {}};
    palette.settings.push_back({"Palette", {"NTSC", "PAL"}, 0});
    views_ = {objects, palette};
    cartridgeChanged();
}

void A26Debugger::cartridgeChanged()
{
    regions_.clear();
    regionIds_.clear();
    const auto add = [&](Region id, std::string name, std::size_t size, bool writable) {
        regions_.push_back({std::move(name), static_cast<std::uint32_t>(size), writable});
        regionIds_.push_back(id);
    };
    add(CpuBus, "CPU bus", 0x10000, true);
    add(RiotRam, "RIOT RAM", 128, true);
    add(TiaRegisters, "TIA write registers", 64, false);
    if (sys_.cart_.romSize() > 0)
        add(CartRom, std::string("Cartridge ROM (") + Cartridge::name(sys_.cart_.type()) + ")", sys_.cart_.romSize(), false);
    if (!sys_.cart_.ram().empty())
        add(CartRam, "Cartridge RAM", sys_.cart_.ram().size(), true);
}

DebugControl& A26Debugger::control() { return sys_.debug_; }

// --- registers -------------------------------------------------------------------------------

int A26Debugger::objectX(int counter, int offset) const
{
    // Position counters only advance on visible pixels; the object starts drawing `offset` + 1
    // pixels after its counter passes 156.
    const int h = sys_.tia_.hcounter();
    const int x = h >= Tia::kHBlank ? h - Tia::kHBlank : 0;
    const int start = x + (156 - counter + Tia::kWidth) % Tia::kWidth;
    return (start + offset + 1) % Tia::kWidth;
}

std::vector<RegisterInfo> A26Debugger::registers()
{
    const auto& cpu = sys_.cpu_;
    const auto& tia = sys_.tia_;
    const auto& riot = sys_.riot_;
    const auto& regs = tia.writeRegisters();
    const auto dec = [](std::string group, std::string name, int bits, std::uint64_t value) {
        RegisterInfo r{std::move(group), std::move(name), bits, value, {}, false};
        r.hex = false;
        return r;
    };
    std::vector<RegisterInfo> r = {
        {"CPU", "A", 8, cpu.a, {}, true},
        {"CPU", "X", 8, cpu.x, {}, true},
        {"CPU", "Y", 8, cpu.y, {}, true},
        {"CPU", "S", 8, cpu.s, {}, true},
        {"CPU", "PC", 16, cpu.pc, {}, true},
        {"CPU", "P", 8, cpu.p, "NV-BDIZC", true},
    };
    r.push_back(dec("CPU", "Cycles", 64, sys_.cycles_));

    r.push_back(dec("TIA", "Line", 16, static_cast<std::uint64_t>(tia.frameLine())));
    r.push_back(dec("TIA", "Clock", 8, static_cast<std::uint64_t>(tia.hcounter())));
    r.push_back({"TIA", "VSYNC", 8, regs[0x00], "------S-", false});
    r.push_back({"TIA", "VBLANK", 8, regs[0x01], "DL----B-", false});
    r.push_back({"TIA", "CTRLPF", 8, regs[CTRLPF], "--WW-PSR", false});
    const auto p0 = tia.player(0), p1 = tia.player(1), m0 = tia.missile(0), m1 = tia.missile(1), bl = tia.ball();
    const int wide0 = (regs[NUSIZ0] & 7) == 5 || (regs[NUSIZ0] & 7) == 7;
    const int wide1 = (regs[NUSIZ0 + 1] & 7) == 5 || (regs[NUSIZ0 + 1] & 7) == 7;
    r.push_back(dec("TIA", "P0 x", 8, static_cast<std::uint64_t>(objectX(p0.counter, 5 + wide0))));
    r.push_back(dec("TIA", "P1 x", 8, static_cast<std::uint64_t>(objectX(p1.counter, 5 + wide1))));
    r.push_back(dec("TIA", "M0 x", 8, static_cast<std::uint64_t>(objectX(m0.counter, 4))));
    r.push_back(dec("TIA", "M1 x", 8, static_cast<std::uint64_t>(objectX(m1.counter, 4))));
    r.push_back(dec("TIA", "BL x", 8, static_cast<std::uint64_t>(objectX(bl.counter, 4))));
    // Collision latches in register order: M0P1 M0P0 M1P0 M1P1 P0PF P0BL P1PF P1BL M0PF M0BL
    // M1PF M1BL BLPF - P0P1 M0M1 (bit 0 first).
    r.push_back({"TIA", "Collisions", 16, tia.collisions(), {}, false});

    r.push_back({"RIOT", "INTIM", 8, riot.timer(), {}, false});
    r.push_back(dec("RIOT", "Interval", 16, static_cast<std::uint64_t>(riot.interval())));
    r.push_back({"RIOT", "TIMINT", 8, riot.flags(), "TE------", false});
    r.push_back({"RIOT", "SWCHA", 8, riot.peek(0x280), {}, false});
    r.push_back({"RIOT", "SWACNT", 8, riot.ddrA(), {}, false});
    r.push_back({"RIOT", "SWCHB", 8, riot.peek(0x282), {}, false});
    r.push_back({"RIOT", "SWBCNT", 8, riot.ddrB(), {}, false});

    const auto banks = sys_.cart_.banks();
    const std::string cart = std::string("Cartridge ") + Cartridge::name(sys_.cart_.type());
    r.push_back(dec(cart, "Bank", 16, banks[0]));
    if (sys_.cart_.type() == Cartridge::Type::E0) {
        r.push_back(dec(cart, "Slice 1", 16, banks[1]));
        r.push_back(dec(cart, "Slice 2", 16, banks[2]));
    }
    return r;
}

void A26Debugger::setRegister(std::size_t index, std::uint64_t value)
{
    auto& cpu = sys_.cpu_;
    const auto byte = static_cast<std::uint8_t>(value);
    switch (index) {
    case 0: cpu.a = byte; break;
    case 1: cpu.x = byte; break;
    case 2: cpu.y = byte; break;
    case 3: cpu.s = byte; break;
    case 4:
        cpu.pc = static_cast<std::uint16_t>(value);
        sys_.debug_.resetExecution();
        break;
    case 5: cpu.p = static_cast<std::uint8_t>(byte | 0x20); break;
    default: break;
    }
}

std::uint32_t A26Debugger::programCounter() { return sys_.cpu_.pc; }

// --- memory ----------------------------------------------------------------------------------

std::uint8_t A26Debugger::peek(int region, std::uint32_t address)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return 0;
    switch (regionIds_[static_cast<std::size_t>(region)]) {
    case CpuBus: return sys_.peek(static_cast<std::uint16_t>(address));
    case RiotRam: return sys_.riot_.ram()[address];
    case TiaRegisters: return sys_.tia_.writeRegisters()[address];
    case CartRom: return sys_.cart_.rom()[address];
    case CartRam: return sys_.cart_.ram()[address];
    default: return 0;
    }
}

void A26Debugger::poke(int region, std::uint32_t address, std::uint8_t value)
{
    if (region < 0 || region >= static_cast<int>(regions_.size()) || address >= regions_[static_cast<std::size_t>(region)].size)
        return;
    switch (regionIds_[static_cast<std::size_t>(region)]) {
    case CpuBus:
        // Only RIOT RAM: other writes (TIA, RIOT ports, hotspots) would have side effects.
        if ((address & 0x1280) == 0x0080)
            sys_.riot_.ram()[address & 0x7F] = value;
        break;
    case RiotRam: sys_.riot_.ram()[address] = value; break;
    case CartRam: sys_.cart_.ram()[address] = value; break;
    default: break;
    }
}

// --- code ------------------------------------------------------------------------------------

Instruction A26Debugger::disassemble(std::uint32_t address)
{
    std::array<std::uint8_t, 3> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = peek(CpuBus, (address + static_cast<std::uint32_t>(i)) & 0xFFFF);
    const auto d = cpu::m6502::disassemble(static_cast<std::uint16_t>(address), bytes);
    return {d.text, d.length, d.isCall};
}

void A26Debugger::stepInstruction()
{
    if (!sys_.loaded_)
        return;
    sys_.cpu_.step();
    // The picture shows the frame as drawn so far. If the step completed a frame, the next
    // runFrame() starts a new one.
    if (sys_.tia_.frameDone())
        sys_.tia_.clearFrameDone();
    sys_.runAudio();
    sys_.debug_.stepped(sys_.cpu_.pc);
}

// --- viewers ---------------------------------------------------------------------------------

void A26Debugger::renderView(int view, std::span<const int> settings, FrameBuffer& out)
{
    if (view == Objects) {
        out.resize(Tia::kWidth, kObjectRows * kRowHeight);
        renderObjects(out);
    } else if (view == Palette) {
        out.resize(8 * kCellW, 16 * kCellH);
        renderPalette(!settings.empty() && settings[0] == 1, out);
    }
}

void A26Debugger::renderObjects(FrameBuffer& out)
{
    const auto& tia = sys_.tia_;
    const auto& regs = tia.writeRegisters();
    const bool pal = sys_.pal_;
    out.fill(kBackground);
    const auto fillRow = [&](int row, int x, int w, Pixel colour) {
        for (int i = 0; i < w; ++i)
            for (int y = 1; y < kRowHeight - 1; ++y)
                out.set((x + i) % Tia::kWidth, row * kRowHeight + y, colour);
    };
    const auto outline = [&](int row, int x, int w) {
        for (int i = 0; i < w; ++i) {
            out.set((x + i) % Tia::kWidth, row * kRowHeight + 1, kOutline);
            out.set((x + i) % Tia::kWidth, row * kRowHeight + kRowHeight - 2, kOutline);
        }
        for (int y = 1; y < kRowHeight - 1; ++y) {
            out.set(x % Tia::kWidth, row * kRowHeight + y, kOutline);
            out.set((x + w - 1) % Tia::kWidth, row * kRowHeight + y, kOutline);
        }
    };

    // Playfield: the 20 bits of PF0-PF2, then the right half (repeated or reflected).
    const Pixel pfColour = Tia::colour(regs[COLUPF], pal);
    for (int i = 0; i < 40; ++i) {
        int index = i < 20 ? i : ((regs[CTRLPF] & 1) ? 39 - i : i - 20);
        bool on;
        if (index < 4)
            on = regs[PF0] & (0x10 << index);
        else if (index < 12)
            on = regs[PF1] & (0x80 >> (index - 4));
        else
            on = regs[PF2] & (0x01 << (index - 12));
        fillRow(0, i * 4, 4, on ? pfColour : Tia::colour(regs[COLUBK], pal));
    }

    for (int p = 0; p < 2; ++p) {
        const std::uint8_t nusiz = regs[NUSIZ0 + p];
        const int scale = (nusiz & 7) == 5 ? 2 : (nusiz & 7) == 7 ? 4 : 1;
        const int x = objectX(tia.player(p).counter, 5 + (scale > 1 ? 1 : 0));
        const std::uint8_t grp = regs[GRP0 + p];
        const bool reflect = regs[REFP0 + p] & 0x08;
        const Pixel colour = Tia::colour(regs[COLUP0 + p], pal);
        for (const int c : copies(nusiz)) {
            outline(1 + p, x + c, 8 * scale);
            for (int bit = 0; bit < 8; ++bit)
                if (grp & (reflect ? (1 << bit) : (0x80 >> bit)))
                    fillRow(1 + p, x + c + bit * scale, scale, colour);
        }

        const int width = 1 << ((nusiz >> 4) & 3);
        const int mx = objectX(tia.missile(p).counter, 4);
        const bool enabled = regs[ENAM0 + p] & 0x02;
        for (const int c : copies(nusiz)) {
            if (enabled)
                fillRow(3 + p, mx + c, width, colour);
            else
                outline(3 + p, mx + c, std::max(width, 2));
        }
    }

    const int bw = 1 << ((regs[CTRLPF] >> 4) & 3);
    const int bx = objectX(tia.ball().counter, 4);
    if (regs[ENABL] & 0x02)
        fillRow(5, bx, bw, pfColour);
    else
        outline(5, bx, std::max(bw, 2));
}

void A26Debugger::renderPalette(bool pal, FrameBuffer& out)
{
    for (int hue = 0; hue < 16; ++hue)
        for (int lum = 0; lum < 8; ++lum) {
            const Pixel c = Tia::colour(static_cast<std::uint8_t>(hue * 16 + lum * 2), pal);
            for (int y = 0; y < kCellH; ++y)
                for (int x = 0; x < kCellW; ++x)
                    out.set(lum * kCellW + x, hue * kCellH + y, c);
        }
}

std::string A26Debugger::describeView(int view, std::span<const int> settings, int x, int y)
{
    if (view == Palette) {
        if (x < 0 || y < 0 || x >= 8 * kCellW || y >= 16 * kCellH)
            return {};
        (void)settings;
        return "Colour " + hex(static_cast<unsigned>((y / kCellH) * 16 + (x / kCellW) * 2), 2);
    }
    if (view != Objects || y < 0 || y >= kObjectRows * kRowHeight)
        return {};
    const auto& tia = sys_.tia_;
    const auto& regs = tia.writeRegisters();
    const int row = y / kRowHeight;
    std::string s = kRowNames[row];
    switch (row) {
    case 0:
        s += ": PF0 " + hex(regs[PF0], 2) + "  PF1 " + hex(regs[PF1], 2) + "  PF2 " + hex(regs[PF2], 2) + "  CTRLPF " +
             hex(regs[CTRLPF], 2) + ((regs[CTRLPF] & 1) ? " (reflected)" : "");
        break;
    case 1:
    case 2: {
        const int p = row - 1;
        const auto info = tia.player(p);
        const std::uint8_t nusiz = regs[NUSIZ0 + p];
        const bool wide = (nusiz & 7) == 5 || (nusiz & 7) == 7;
        s += ": x " + std::to_string(objectX(info.counter, 5 + (wide ? 1 : 0))) + "  GRP " + hex(regs[GRP0 + p], 2) +
             "  NUSIZ " + hex(nusiz, 2) + "  HM " + hex(info.hm, 2) + ((regs[REFP0 + p] & 0x08) ? "  reflected" : "");
        break;
    }
    case 3:
    case 4: {
        const int m = row - 3;
        const auto info = tia.missile(m);
        s += ": x " + std::to_string(objectX(info.counter, 4)) + "  width " +
             std::to_string(1 << ((regs[NUSIZ0 + m] >> 4) & 3)) + ((regs[ENAM0 + m] & 2) ? "  enabled" : "  disabled") +
             "  HM " + hex(info.hm, 2);
        break;
    }
    default: {
        const auto info = tia.ball();
        s += ": x " + std::to_string(objectX(info.counter, 4)) + "  width " + std::to_string(1 << ((regs[CTRLPF] >> 4) & 3)) +
             ((regs[ENABL] & 2) ? "  enabled" : "  disabled") + "  HM " + hex(info.hm, 2);
        break;
    }
    }
    return s;
}

} // namespace emu::systems::atari2600
