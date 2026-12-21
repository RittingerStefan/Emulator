#include "Tia.h"

#include <algorithm>
#include <cmath>

namespace emu::systems::atari2600 {

namespace {

// Write registers (A5-A0).
enum Reg : std::uint8_t {
    VSYNC = 0x00, VBLANK = 0x01, WSYNC = 0x02, RSYNC = 0x03, NUSIZ0 = 0x04, NUSIZ1 = 0x05,
    COLUP0 = 0x06, COLUP1 = 0x07, COLUPF = 0x08, COLUBK = 0x09, CTRLPF = 0x0A, REFP0 = 0x0B,
    REFP1 = 0x0C, PF0 = 0x0D, PF1 = 0x0E, PF2 = 0x0F, RESP0 = 0x10, RESP1 = 0x11, RESM0 = 0x12,
    RESM1 = 0x13, RESBL = 0x14, GRP0 = 0x1B, GRP1 = 0x1C, ENAM0 = 0x1D, ENAM1 = 0x1E,
    ENABL = 0x1F, HMP0 = 0x20, HMP1 = 0x21, HMM0 = 0x22, HMM1 = 0x23, HMBL = 0x24, VDELP0 = 0x25,
    VDELP1 = 0x26, VDELBL = 0x27, RESMP0 = 0x28, RESMP1 = 0x29, HMOVE = 0x2A, HMCLR = 0x2B,
    CXCLR = 0x2C,
};

// Collision latch bits, in the order the read registers report them: register n holds bit
// 2n in D7 and bit 2n+1 in D6.
enum Collision : std::uint16_t {
    M0P1 = 1 << 0, M0P0 = 1 << 1,  // CXM0P
    M1P0 = 1 << 2, M1P1 = 1 << 3,  // CXM1P
    P0PF = 1 << 4, P0BL = 1 << 5,  // CXP0FB
    P1PF = 1 << 6, P1BL = 1 << 7,  // CXP1FB
    M0PF = 1 << 8, M0BL = 1 << 9,  // CXM0FB
    M1PF = 1 << 10, M1BL = 1 << 11, // CXM1FB
    BLPF = 1 << 12,                // CXBLPF (D6 unused)
    P0P1 = 1 << 14, M0M1 = 1 << 15, // CXPPMM (register 7: bits 14 / 15)
};

// Position counter values at which a copy starts: 1 = main copy, 2 = other copies.
int decode(std::uint8_t nusiz, std::uint8_t counter)
{
    if (counter == 156)
        return 1;
    switch (nusiz & 0x07) {
    case 1: return counter == 12 ? 2 : 0;
    case 2: return counter == 28 ? 2 : 0;
    case 3: return (counter == 12 || counter == 28) ? 2 : 0;
    case 4: return counter == 60 ? 2 : 0;
    case 6: return (counter == 28 || counter == 60) ? 2 : 0;
    default: return 0;
    }
}

constexpr std::uint8_t reverseBits(std::uint8_t v)
{
    v = static_cast<std::uint8_t>(((v & 0xF0) >> 4) | ((v & 0x0F) << 4));
    v = static_cast<std::uint8_t>(((v & 0xCC) >> 2) | ((v & 0x33) << 2));
    return static_cast<std::uint8_t>(((v & 0xAA) >> 1) | ((v & 0x55) << 1));
}

// Stella's "Standard" NTSC palette (PaletteHandler.cxx), indexed by COLUxx >> 1.
constexpr std::uint32_t kNtscPalette[128] = {
    0x000000, 0x4a4a4a, 0x6f6f6f, 0x8e8e8e, 0xaaaaaa, 0xc0c0c0, 0xd6d6d6, 0xececec,
    0x484800, 0x69690f, 0x86861d, 0xa2a22a, 0xbbbb35, 0xd2d240, 0xe8e84a, 0xfcfc54,
    0x7c2c00, 0x904811, 0xa26221, 0xb47a30, 0xc3903d, 0xd2a44a, 0xdfb755, 0xecc860,
    0x901c00, 0xa33915, 0xb55328, 0xc66c3a, 0xd5824a, 0xe39759, 0xf0aa67, 0xfcbc74,
    0x940000, 0xa71a1a, 0xb83232, 0xc84848, 0xd65c5c, 0xe46f6f, 0xf08080, 0xfc9090,
    0x840064, 0x97197a, 0xa8308f, 0xb846a2, 0xc659b3, 0xd46cc3, 0xe07cd2, 0xec8ce0,
    0x500084, 0x68199a, 0x7d30ad, 0x9246c0, 0xa459d0, 0xb56ce0, 0xc57cee, 0xd48cfc,
    0x140090, 0x331aa3, 0x4e32b5, 0x6848c6, 0x7f5cd5, 0x956fe3, 0xa980f0, 0xbc90fc,
    0x000094, 0x181aa7, 0x2d32b8, 0x4248c8, 0x545cd6, 0x656fe4, 0x7580f0, 0x8490fc,
    0x001c88, 0x183b9d, 0x2d57b0, 0x4272c2, 0x548ad2, 0x65a0e1, 0x75b5ef, 0x84c8fc,
    0x003064, 0x185080, 0x2d6d98, 0x4288b0, 0x54a0c5, 0x65b7d9, 0x75cceb, 0x84e0fc,
    0x004030, 0x18624e, 0x2d8169, 0x429e82, 0x54b899, 0x65d1ae, 0x75e7c2, 0x84fcd4,
    0x004400, 0x1a661a, 0x328432, 0x48a048, 0x5cba5c, 0x6fd26f, 0x80e880, 0x90fc90,
    0x143c00, 0x355f18, 0x527e2d, 0x6e9c42, 0x87b754, 0x9ed065, 0xb4e775, 0xc8fc84,
    0x303800, 0x505916, 0x6d762b, 0x88923e, 0xa0ab4f, 0xb7c25f, 0xccd86e, 0xe0ec7c,
    0x482c00, 0x694d14, 0x866a26, 0xa28638, 0xbb9f47, 0xd2b656, 0xe8cc63, 0xfce070,
};

// Stella's "Standard" PAL palette, indexed the same way.
constexpr std::uint32_t kPalPalette[128] = {
    0x0b0b0b, 0x333333, 0x595959, 0x7b7b7b, 0x999999, 0xb6b6b6, 0xcfcfcf, 0xe6e6e6,
    0x0b0b0b, 0x333333, 0x595959, 0x7b7b7b, 0x999999, 0xb6b6b6, 0xcfcfcf, 0xe6e6e6,
    0x3b2400, 0x664700, 0x8b7000, 0xac9200, 0xc5ae36, 0xdec85e, 0xf7e27f, 0xfff19e,
    0x004500, 0x006f00, 0x3b9200, 0x65b009, 0x85ca3d, 0xa3e364, 0xbffc84, 0xd5ffa5,
    0x590000, 0x802700, 0xa15700, 0xbc7937, 0xd6985f, 0xeeb381, 0xffce9e, 0xffdcbd,
    0x004900, 0x007200, 0x169216, 0x45af45, 0x6bc96b, 0x8be38b, 0xa9fba9, 0xc5ffc5,
    0x640012, 0x890821, 0xa73d4d, 0xc26472, 0xdc8491, 0xf4a3ae, 0xffbeca, 0xffdae0,
    0x003d29, 0x006a48, 0x048e63, 0x3caa84, 0x62c5a2, 0x83dfbe, 0xa1f8d9, 0xbeffe9,
    0x550046, 0x88006e, 0xa5318d, 0xc159aa, 0xda7cc5, 0xf39adf, 0xffb9f3, 0xffd4f6,
    0x003651, 0x005a7d, 0x117e9c, 0x429cb8, 0x68b7d2, 0x88d2eb, 0xa6ebff, 0xc3ffff,
    0x4c007c, 0x75009d, 0x932eb8, 0xaf57d2, 0xca7aeb, 0xe499ff, 0xecb7ff, 0xf3d4ff,
    0x002d83, 0x003ea4, 0x2d65bf, 0x5685da, 0x79a2f2, 0x99bfff, 0xb7dbff, 0xd3f5ff,
    0x220096, 0x5200b6, 0x7538cf, 0x945fe8, 0xb181ff, 0xc5a0ff, 0xd6bdff, 0xe8daff,
    0x00009a, 0x241db6, 0x504ad0, 0x746fe9, 0x928eff, 0xb1adff, 0xcecaff, 0xe9e5ff,
    0x0b0b0b, 0x333333, 0x595959, 0x7b7b7b, 0x999999, 0xb6b6b6, 0xcfcfcf, 0xe6e6e6,
    0x0b0b0b, 0x333333, 0x595959, 0x7b7b7b, 0x999999, 0xb6b6b6, 0xcfcfcf, 0xe6e6e6,
};

} // namespace

Pixel Tia::colour(std::uint8_t colu, bool pal) { return 0xFF000000u | (pal ? kPalPalette : kNtscPalette)[colu >> 1]; }

namespace {

// sRGB <-> linear light, for blending frames: averaging the encoded values would make
// something shown on every 2nd frame look much darker than it does on a CRT.
struct Gamma {
    std::array<float, 256> toLinear{};
    std::array<std::uint8_t, 4096> toSrgb{}; // indexed by linear * 4095
    Gamma()
    {
        for (int i = 0; i < 256; ++i) {
            const double c = i / 255.0;
            toLinear[static_cast<std::size_t>(i)] =
                static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        for (int i = 0; i < 4096; ++i) {
            const double l = i / 4095.0;
            const double c = l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
            toSrgb[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0));
        }
    }
};

const Gamma& gamma()
{
    static const Gamma g;
    return g;
}

} // namespace

FrameView Tia::picture(int blendFrames) const
{
    const std::uint32_t* palette = pal_ ? kPalPalette : kNtscPalette;
    const auto rgb = [&](std::uint8_t index) { return index == kBlank ? 0xFF000000u : 0xFF000000u | palette[index]; };
    const int n = std::clamp(blendFrames, 1, kMaxBlendFrames);
    if (n == 1) {
        for (std::size_t i = 0; i < frame_.size(); ++i)
            rgb_[i] = rgb(frame_[i]);
        return {rgb_.data(), kWidth, kHeight, kWidth};
    }

    // Frames by age: 0 = this one, 1 = the previous one, ...
    std::array<const IndexFrame*, kMaxBlendFrames> colours{&frame_};
    std::array<const IndexFrame*, kMaxBlendFrames> objects{&objects_};
    for (int k = 1; k < n; ++k) {
        const std::size_t slot = (historyPos_ + history_.size() - static_cast<std::size_t>(k - 1)) % history_.size();
        colours[static_cast<std::size_t>(k)] = &history_[slot];
        objects[static_cast<std::size_t>(k)] = &objectHistory_[slot];
    }
    // Whether `mask`'s objects drew anything near (x, y) in a frame younger than `age`: then
    // what they drew at (x, y) back then is where they were, not something still to show.
    constexpr int kNear = 8; // pixels / lines: more than objects move between appearances
    const auto redrawnNear = [&](int x, int y, std::uint8_t mask, int age) {
        const int x0 = std::max(0, x - kNear), x1 = std::min(kWidth - 1, x + kNear);
        const int y0 = std::max(0, y - kNear), y1 = std::min(kHeight - 1, y + kNear);
        for (int k = 0; k < age; ++k) {
            const auto& o = *objects[static_cast<std::size_t>(k)];
            for (int yy = y0; yy <= y1; ++yy)
                for (int xx = x0; xx <= x1; ++xx)
                    if (o[static_cast<std::size_t>(yy * kWidth + xx)] & mask)
                        return true;
        }
        return false;
    };

    const auto& g = gamma();
    std::array<std::array<float, 3>, 129> linear{}; // linear-light colour of every index
    for (std::size_t i = 0; i < linear.size(); ++i) {
        const Pixel p = rgb(static_cast<std::uint8_t>(i));
        for (int c = 0; c < 3; ++c)
            linear[i][static_cast<std::size_t>(c)] = g.toLinear[(p >> (16 - 8 * c)) & 0xFF];
    }

    const std::uint8_t* c0 = frame_.data();
    const std::uint8_t* c1 = colours[1]->data();
    const std::uint8_t* c2 = colours[std::min(2, n - 1)]->data();
    const std::uint8_t* c3 = colours[static_cast<std::size_t>(n - 1)]->data();
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const auto i = static_cast<std::size_t>(y * kWidth + x);
            // The same colour in every frame (nearly every pixel): every rule below gives it.
            if (c0[i] == c1[i] && c0[i] == c2[i] && c0[i] == c3[i]) {
                rgb_[i] = rgb(c0[i]);
                continue;
            }
            const auto average = [&](auto included) {
                const std::uint8_t first = frame_[i];
                bool same = true;
                int count = 0;
                std::array<float, 3> sum{};
                for (int k = 0; k < n; ++k) {
                    if (!included(k))
                        continue;
                    const std::uint8_t c = (*colours[static_cast<std::size_t>(k)])[i];
                    same = same && c == first;
                    const auto& l = linear[c];
                    sum[0] += l[0];
                    sum[1] += l[1];
                    sum[2] += l[2];
                    ++count;
                }
                if (same) // the usual case: nothing changed here
                    return rgb(first);
                const float scale = 4095.0f / static_cast<float>(count);
                Pixel p = 0xFF000000u;
                for (int c = 0; c < 3; ++c)
                    p |= static_cast<Pixel>(g.toSrgb[static_cast<std::size_t>(std::lround(sum[static_cast<std::size_t>(c)] * scale))])
                         << (16 - 8 * c);
                return p;
            };
            // An object drawn here now shows in its colour, averaged over the frames in which
            // it was drawn here too (games recolour objects shared between frames, e.g. Pac-Man's
            // power pellets take the colour of the ghost drawn in that frame).
            if (const std::uint8_t now = (*objects[0])[i]) {
                int run = 1;
                while (run < n && ((*objects[static_cast<std::size_t>(run)])[i] & now))
                    ++run;
                rgb_[i] = average([&](int k) { return k < run; });
                continue;
            }
            // An object drawn here recently, and not drawn near here since (so it did not
            // move away): it is one shown on alternate frames, and stays lit, like on a CRT.
            int shown = -1;
            for (int k = 1; k < n && shown < 0; ++k) {
                const std::uint8_t mask = (*objects[static_cast<std::size_t>(k)])[i];
                if (mask && !redrawnNear(x, y, mask, k))
                    shown = k;
            }
            if (shown > 0) {
                rgb_[i] = rgb((*colours[static_cast<std::size_t>(shown)])[i]);
                continue;
            }
            // Otherwise the average, in linear light, of the playfield / background here
            // (frames where an object passed through are left out: no trails).
            rgb_[i] = average([&](int k) { return (*objects[static_cast<std::size_t>(k)])[i] == 0; });
        }
    }
    return {rgb_.data(), kWidth, kHeight, kWidth};
}

Tia::Tia() { reset(); }

void Tia::reset()
{
    regs_.fill(0);
    hctr_ = 0;
    clock_ = 0;
    hblank_ = true;
    extendedHblank_ = false;
    wsync_ = false;
    vsync_ = false;
    vblank_ = 0;
    frameLine_ = 0;
    frameDone_ = false;
    lastFrameLines_ = 262;
    frameLines_ = 0;
    movementInProgress_ = false;
    movementClock_ = 0;
    p0_ = {};
    p1_ = {};
    m0_ = {};
    m1_ = {};
    ball_ = {};
    pf0_ = pf1_ = pf2_ = ctrlpf_ = 0;
    pfReflectLatched_ = false;
    pfOn_ = false;
    colup0_ = colup1_ = colupf_ = colubk_ = 0;
    collisions_ = 0;
    fireLatched_ = {false, false};
    dumpReleased_ = 0;
    queueCount_ = 0;
    frame_.fill(kBlank);
    objects_.fill(0);
    for (auto& f : history_)
        f.fill(kBlank);
    for (auto& f : objectHistory_)
        f.fill(0);
    historyPos_ = 0;
}

// --- registers -----------------------------------------------------------------------------

void Tia::write(std::uint8_t address, std::uint8_t value)
{
    address &= 0x3F;
    regs_[address] = value;
    switch (address) {
    case PF0:
    case PF1:
    case PF2: push(address, value, 2); break;
    case GRP0:
    case GRP1:
    case ENAM0:
    case ENAM1:
    case ENABL:
    case REFP0:
    case REFP1:
    case VBLANK: push(address, value, 1); break;
    case HMP0:
    case HMP1:
    case HMM0:
    case HMM1:
    case HMBL:
    case HMCLR: push(address, value, 2); break;
    case HMOVE: push(address, value, 6); break;
    default: apply(address, value); break;
    }
}

void Tia::push(std::uint8_t address, std::uint8_t value, std::uint8_t delay)
{
    if (queueCount_ == queue_.size()) { // cannot happen with real code (one write per CPU cycle)
        apply(address, value);
        return;
    }
    queue_[queueCount_++] = {address, value, delay};
}

void Tia::runQueue()
{
    // Entries are applied at the start of the clock `delay` clocks after the write.
    std::uint8_t kept = 0;
    for (std::uint8_t i = 0; i < queueCount_; ++i) {
        Pending e = queue_[i];
        if (e.remaining == 0) {
            apply(e.address, e.value);
        } else {
            --e.remaining;
            queue_[kept++] = e;
        }
    }
    // apply() never pushes, so entries cannot have been added meanwhile.
    queueCount_ = kept;
}

std::uint8_t Tia::resetCounter() const
{
    if (!hblank_)
        return 157;
    return hctr_ >= 73 ? 158 : 159; // late in an HMOVE-extended blank
}

void Tia::resetPlayer(Player& p)
{
    const std::uint8_t counter = resetCounter();
    p.counter = counter;
    // A reset during the first clocks of a copy's start sequence moves that copy too.
    if (p.rendering && p.renderCounter + 5 < 4)
        p.renderCounter = static_cast<std::int8_t>(-5 + (counter - 157));
}

void Tia::resetMissile(Missile& m)
{
    const std::uint8_t counter = resetCounter();
    m.counter = counter;
    if (m.rendering && m.renderCounter < 0)
        m.renderCounter = static_cast<std::int8_t>(-4 + (counter - 157));
}

void Tia::resetBall(Ball& b)
{
    // Unlike the others, the ball starts drawing right away (4 clocks later).
    const std::uint8_t counter = resetCounter();
    b.counter = counter;
    b.rendering = true;
    b.renderCounter = static_cast<std::int8_t>(-4 + (counter - 157));
}

void Tia::setNusizPlayer(Player& p, std::uint8_t value)
{
    p.nusiz = value & 0x07;
    p.divider = p.nusiz == 5 ? 2 : p.nusiz == 7 ? 4 : 1;
}

void Tia::apply(std::uint8_t address, std::uint8_t value)
{
    switch (address) {
    case VSYNC: {
        const bool on = value & 0x02;
        if (on && !vsync_) {
            // A new frame begins: the one drawn so far is complete.
            lastFrameLines_ = frameLines_;
            frameLines_ = 0;
            frameDone_ = true;
        } else if (!on && vsync_) {
            startFrame();
        }
        vsync_ = on;
        break;
    }
    case VBLANK:
        if ((vblank_ & 0x80) && !(value & 0x80))
            dumpReleased_ = clock_; // the paddle capacitors start charging
        if ((value & 0x40) && !(vblank_ & 0x40))
            fireLatched_ = {false, false};
        vblank_ = value;
        break;
    case WSYNC: wsync_ = true; break;
    case RSYNC: hctr_ = kClocksPerLine - 3; break;
    case NUSIZ0:
        setNusizPlayer(p0_, value);
        m0_.nusiz = value & 0x07;
        m0_.width = static_cast<std::uint8_t>(1 << ((value >> 4) & 3));
        break;
    case NUSIZ1:
        setNusizPlayer(p1_, value);
        m1_.nusiz = value & 0x07;
        m1_.width = static_cast<std::uint8_t>(1 << ((value >> 4) & 3));
        break;
    case COLUP0: colup0_ = value & 0xFE; break;
    case COLUP1: colup1_ = value & 0xFE; break;
    case COLUPF: colupf_ = value & 0xFE; break;
    case COLUBK: colubk_ = value & 0xFE; break;
    case CTRLPF:
        ctrlpf_ = value;
        ball_.width = static_cast<std::uint8_t>(1 << ((value >> 4) & 3));
        break;
    case REFP0: p0_.reflect = value & 0x08; break;
    case REFP1: p1_.reflect = value & 0x08; break;
    case PF0: pf0_ = value; break;
    case PF1: pf1_ = value; break;
    case PF2: pf2_ = value; break;
    case RESP0: resetPlayer(p0_); break;
    case RESP1: resetPlayer(p1_); break;
    case RESM0: resetMissile(m0_); break;
    case RESM1: resetMissile(m1_); break;
    case RESBL: resetBall(ball_); break;
    case GRP0:
        p0_.grpNew = value;
        p1_.grpOld = p1_.grpNew;
        break;
    case GRP1:
        p1_.grpNew = value;
        p0_.grpOld = p0_.grpNew;
        ball_.enabledOld = ball_.enabledNew;
        break;
    case ENAM0: m0_.enabled = value & 0x02; break;
    case ENAM1: m1_.enabled = value & 0x02; break;
    case ENABL: ball_.enabledNew = value & 0x02; break;
    case HMP0: p0_.hmClocks = static_cast<std::uint8_t>((value >> 4) ^ 0x08); break;
    case HMP1: p1_.hmClocks = static_cast<std::uint8_t>((value >> 4) ^ 0x08); break;
    case HMM0: m0_.hmClocks = static_cast<std::uint8_t>((value >> 4) ^ 0x08); break;
    case HMM1: m1_.hmClocks = static_cast<std::uint8_t>((value >> 4) ^ 0x08); break;
    case HMBL: ball_.hmClocks = static_cast<std::uint8_t>((value >> 4) ^ 0x08); break;
    case VDELP0: p0_.vdel = value & 0x01; break;
    case VDELP1: p1_.vdel = value & 0x01; break;
    case VDELBL: ball_.vdel = value & 0x01; break;
    case RESMP0: m0_.resmp = value & 0x02; break;
    case RESMP1: m1_.resmp = value & 0x02; break;
    case HMOVE:
        movementClock_ = 0;
        movementInProgress_ = true;
        extendedHblank_ = true;
        p0_.moving = p1_.moving = m0_.moving = m1_.moving = ball_.moving = true;
        break;
    case HMCLR:
        p0_.hmClocks = p1_.hmClocks = m0_.hmClocks = m1_.hmClocks = ball_.hmClocks = 8;
        for (const auto reg : {HMP0, HMP1, HMM0, HMM1, HMBL})
            regs_[reg] = 0;
        break;
    case CXCLR: collisions_ = 0; break;
    default: break; // audio registers and unused addresses
    }
}

bool Tia::inputBit(int index) const
{
    if (index < 4) { // INPT0-3: paddle capacitors
        if (vblank_ & 0x80)
            return false; // dumped to ground
        const std::int64_t charge = paddleCharge_[static_cast<std::size_t>(index)];
        return charge >= 0 && clock_ - dumpReleased_ >= static_cast<std::uint64_t>(charge);
    }
    const auto i = static_cast<std::size_t>(index - 4); // INPT4-5: fire buttons, 0 = pressed
    const bool pressed = fire_[i] || ((vblank_ & 0x40) && fireLatched_[i]);
    return !pressed;
}

std::uint8_t Tia::peek(std::uint8_t address) const
{
    address &= 0x0F;
    if (address < 8) {
        const int b7 = address * 2, b6 = address * 2 + 1;
        std::uint8_t v = 0;
        if (address == 7) { // CXPPMM
            v |= (collisions_ & P0P1) ? 0x80 : 0;
            v |= (collisions_ & M0M1) ? 0x40 : 0;
            return v;
        }
        if (collisions_ & (1u << b7))
            v |= 0x80;
        if (address != 6 && (collisions_ & (1u << b6)))
            v |= 0x40;
        return v;
    }
    if (address < 14)
        return inputBit(address - 8) ? 0x80 : 0x00;
    return 0;
}

std::uint8_t Tia::read(std::uint8_t address) { return peek(address); }

void Tia::setFireButton(int port, bool pressed)
{
    const auto i = static_cast<std::size_t>(port & 1);
    fire_[i] = pressed;
    if (pressed && (vblank_ & 0x40))
        fireLatched_[i] = true;
}

// --- objects ---------------------------------------------------------------------------------

void Tia::tickPlayer(Player& p)
{
    std::uint8_t pattern = p.vdel ? p.grpOld : p.grpNew;
    if (!p.reflect)
        pattern = reverseBits(pattern); // bit 7 is drawn first
    const int trip = p.divider == 1 ? 0 : 1;
    p.on = p.rendering && p.renderCounter >= trip && ((pattern >> p.sample) & 1);

    if (const int copy = decode(p.nusiz, p.counter)) {
        p.rendering = true;
        p.sample = 0;
        p.renderCounter = -5;
        p.copy = static_cast<std::uint8_t>(copy);
    } else if (p.rendering) {
        ++p.renderCounter;
        if (p.divider == 1) {
            if (p.renderCounter > 0)
                ++p.sample;
        } else if (p.renderCounter > 1 && ((p.renderCounter - 1) & (p.divider - 1)) == 0) {
            ++p.sample;
        }
        if (p.sample > 7)
            p.rendering = false;
    }
    if (++p.counter >= kWidth)
        p.counter = 0;
}

void Tia::tickMissile(Missile& m, const Player& owner)
{
    m.on = m.rendering && m.renderCounter >= 0 && m.enabled && !m.resmp;
    if (decode(m.nusiz, m.counter) && !m.resmp) {
        m.rendering = true;
        m.renderCounter = -4;
    } else if (m.rendering && ++m.renderCounter >= m.width) {
        m.rendering = false;
    }
    if (++m.counter >= kWidth)
        m.counter = 0;
    // RESMP: the missile stays locked to the centre of its player's main copy.
    if (m.resmp && owner.rendering && owner.sample == 4 && owner.copy == 1) {
        const int back = owner.divider == 1 ? 5 : owner.divider == 2 ? 8 : 12;
        m.counter = static_cast<std::uint8_t>((owner.counter + kWidth - back) % kWidth);
    }
}

void Tia::tickBall(Ball& b)
{
    const bool enabled = b.vdel ? b.enabledOld : b.enabledNew;
    b.on = b.rendering && b.renderCounter >= 0 && enabled;
    if (b.counter == 156) {
        b.rendering = true;
        b.renderCounter = -4;
    } else if (b.rendering && ++b.renderCounter >= b.width) {
        b.rendering = false;
    }
    if (++b.counter >= kWidth)
        b.counter = 0;
}

void Tia::tickPlayfield(int x)
{
    // The playfield register bit is sampled every 4 pixels.
    if (x & 3)
        return;
    int index = x >> 2; // 0-39
    if (index >= 20)
        index = (ctrlpf_ & 0x01) ? 39 - index : index - 20;
    bool bit;
    if (index < 4)
        bit = pf0_ & (0x10 << index);
    else if (index < 12)
        bit = pf1_ & (0x80 >> (index - 4));
    else
        bit = pf2_ & (0x01 << (index - 12));
    pfOn_ = bit;
}

void Tia::tickMovement()
{
    // HMOVE sends a movement clock every 4 colour clocks; during HBLANK each one advances the
    // objects that have not yet had their share.
    if (!movementInProgress_ || (hctr_ & 3))
        return;
    const int step = movementClock_ > 15 ? 0 : movementClock_;
    const auto move = [&](Object& o, auto&& tickIt) {
        if (!o.moving)
            return;
        if (step == o.hmClocks)
            o.moving = false;
        else if (hblank_)
            tickIt();
    };
    move(p0_, [&] { tickPlayer(p0_); });
    move(p1_, [&] { tickPlayer(p1_); });
    move(m0_, [&] { tickMissile(m0_, p0_); });
    move(m1_, [&] { tickMissile(m1_, p1_); });
    move(ball_, [&] { tickBall(ball_); });
    movementInProgress_ = p0_.moving || p1_.moving || m0_.moving || m1_.moving || ball_.moving;
    ++movementClock_;
}

// --- clock -------------------------------------------------------------------------------------

void Tia::tick()
{
    runQueue();
    tickMovement();

    if (hblank_) {
        if (hctr_ == kHBlank - 1 && !extendedHblank_)
            hblank_ = false;
        else if (hctr_ == kHBlank + 7 && extendedHblank_)
            hblank_ = false;
        if (hctr_ >= kHBlank) { // the HMOVE comb: the playfield runs, but nothing is drawn
            tickPlayfield(hctr_ - kHBlank);
            renderPixel(hctr_ - kHBlank, true);
        }
    } else {
        const int x = hctr_ - kHBlank;
        tickPlayfield(x);
        tickPlayer(p0_);
        tickPlayer(p1_);
        tickMissile(m0_, p0_);
        tickMissile(m1_, p1_);
        tickBall(ball_);
        renderPixel(x, false);
    }

    ++clock_;
    if (++hctr_ >= kClocksPerLine)
        nextLine();
}

void Tia::renderPixel(int x, bool comb)
{
    const int row = frameLine_ - topLine_;
    std::uint8_t* out = (row >= 0 && row < kHeight) ? &frame_[static_cast<std::size_t>(row * kWidth + x)] : nullptr;
    if (comb || (vblank_ & 0x02)) {
        if (out) {
            *out = kBlank;
            objects_[static_cast<std::size_t>(out - frame_.data())] = 0;
        }
        return;
    }

    // Collisions.
    const bool p0 = p0_.on, p1 = p1_.on, m0 = m0_.on, m1 = m1_.on, bl = ball_.on, pf = pfOn_;
    std::uint16_t c = 0;
    if (m0 && p1) c |= M0P1;
    if (m0 && p0) c |= M0P0;
    if (m1 && p0) c |= M1P0;
    if (m1 && p1) c |= M1P1;
    if (p0 && pf) c |= P0PF;
    if (p0 && bl) c |= P0BL;
    if (p1 && pf) c |= P1PF;
    if (p1 && bl) c |= P1BL;
    if (m0 && pf) c |= M0PF;
    if (m0 && bl) c |= M0BL;
    if (m1 && pf) c |= M1PF;
    if (m1 && bl) c |= M1BL;
    if (bl && pf) c |= BLPF;
    if (p0 && p1) c |= P0P1;
    if (m0 && m1) c |= M0M1;
    collisions_ |= c;

    if (!out)
        return;
    // Score mode colours the playfield like the players: left half P0, right half P1.
    const bool score = (ctrlpf_ & 0x02) && !(ctrlpf_ & 0x04);
    const std::uint8_t pfColour = score ? (x < kWidth / 2 ? colup0_ : colup1_) : colupf_;
    // The colour, and which movable objects it comes from (for the flicker reduction).
    const std::uint8_t obj0 = static_cast<std::uint8_t>((p0 ? kObjP0 : 0) | (m0 ? kObjM0 : 0));
    const std::uint8_t obj1 = static_cast<std::uint8_t>((p1 ? kObjP1 : 0) | (m1 ? kObjM1 : 0));
    std::uint8_t index = colubk_, objects = 0;
    const auto use = [&](std::uint8_t colour, std::uint8_t from) { index = colour; objects = from; };
    if (ctrlpf_ & 0x04) { // playfield and ball in front
        if (pf) use(pfColour, 0);
        else if (bl) use(colupf_, kObjBL);
        else if (obj0) use(colup0_, obj0);
        else if (obj1) use(colup1_, obj1);
    } else if (score) {
        if (obj0) use(colup0_, obj0);
        else if (pf) use(pfColour, 0);
        else if (obj1) use(colup1_, obj1);
        else if (bl) use(colupf_, kObjBL);
    } else {
        if (obj0) use(colup0_, obj0);
        else if (obj1) use(colup1_, obj1);
        else if (pf) use(pfColour, 0);
        else if (bl) use(colupf_, kObjBL);
    }
    *out = static_cast<std::uint8_t>(index >> 1);
    objects_[static_cast<std::size_t>(out - frame_.data())] = objects;
}

void Tia::nextLine()
{
    hctr_ = 0;
    hblank_ = true;
    extendedHblank_ = false;
    wsync_ = false;
    ++frameLines_;
    if (++frameLine_ >= kMaxLines) {
        // No VSYNC for too long: show what there is and start over.
        lastFrameLines_ = frameLines_;
        frameLines_ = 0;
        frameDone_ = true;
        startFrame();
    }
}

void Tia::startFrame()
{
    frameLine_ = 0;
    // Keep the finished frame for blending.
    historyPos_ = static_cast<std::uint8_t>((historyPos_ + 1) % history_.size());
    history_[historyPos_] = frame_;
    objectHistory_[historyPos_] = objects_;
    frame_.fill(kBlank);
    objects_.fill(0);
}

// --- inspection -------------------------------------------------------------------------------

Tia::ObjectInfo Tia::player(int i) const
{
    const Player& p = i == 0 ? p0_ : p1_;
    return {p.counter, p.rendering, regs_[i == 0 ? HMP0 : HMP1]};
}

Tia::ObjectInfo Tia::missile(int i) const
{
    const Missile& m = i == 0 ? m0_ : m1_;
    return {m.counter, m.rendering, regs_[i == 0 ? HMM0 : HMM1]};
}

Tia::ObjectInfo Tia::ball() const { return {ball_.counter, ball_.rendering, regs_[HMBL]}; }

} // namespace emu::systems::atari2600
