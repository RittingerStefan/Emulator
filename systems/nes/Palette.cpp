#include "Palette.h"

#include <algorithm>
#include <cmath>

namespace emu::systems::nes {

namespace {

constexpr double kPi = 3.14159265358979323846;

// Signal voltages relative to sync, for luma levels 0-3, low and high halves of the wave.
constexpr double kLevels[8] = {0.350, 0.518, 0.962, 1.550, 1.094, 1.506, 1.962, 1.962};
constexpr double kBlack = 0.518;
constexpr double kWhite = 1.962;
constexpr double kAttenuation = 0.746; // colour emphasis darkens parts of the wave
// Chroma gain of the decoding "TV". With this and no gamma adjustment the palette matches
// widely used measured 2C02 palettes (e.g. Mesen's default) to within about one RGB step.
constexpr double kSaturation = 1.55;

Pixel decode(int index)
{
    const int color = index & 0x0F;
    int level = (index >> 4) & 3;
    const int emphasis = (index >> 6) & 7;
    if (color > 13)
        level = 1; // colours $xE/$xF are black

    double low = kLevels[level];
    double high = kLevels[4 + level];
    if (color == 0)
        low = high; // grey column: no chroma, high level only
    if (color > 12)
        high = low;

    // The chroma is a square wave with 12 phases per colour clock: at sample `phase`, the wave
    // of colour c is high when (c + phase) % 12 < 6.
    double y = 0, i = 0, q = 0;
    for (int phase = 0; phase < 12; ++phase) {
        const auto inColorPhase = [phase](int c) { return (c + phase) % 12 < 6; };
        double signal = inColorPhase(color) ? high : low;
        // Each emphasis bit attenuates the signal while the wave of one colour is high
        // (red: colour 0, green: colour 4, blue: colour 8).
        if (((emphasis & 1) && inColorPhase(0)) || ((emphasis & 2) && inColorPhase(4)) ||
            ((emphasis & 4) && inColorPhase(8)))
            signal *= kAttenuation;
        const double v = (signal - kBlack) / (kWhite - kBlack) / 12.0;
        // Demodulation reference phase. The offset of 4 samples lines the hues up with the
        // colour burst: it minimises the difference to measured 2C02 palettes ($01 blue,
        // $06 red, $0A green). With a wrong offset every hue is rotated.
        const double angle = kPi / 6.0 * (phase + 4);
        y += v;
        i += kSaturation * v * std::cos(angle);
        q += kSaturation * v * std::sin(angle);
    }

    // YIQ -> RGB (FCC NTSC matrix). The NTSC signal is already gamma-encoded for a CRT, which
    // is close enough to sRGB, so the values are used as they are.
    const auto toByte = [](double c) { return static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0)); };
    const double r = y + 0.946882 * i + 0.623557 * q;
    const double g = y - 0.274788 * i - 0.635691 * q;
    const double b = y - 1.108545 * i + 1.709007 * q;
    return rgb(toByte(r), toByte(g), toByte(b));
}

} // namespace

const std::array<Pixel, 512>& ntscPalette()
{
    static const std::array<Pixel, 512> palette = [] {
        std::array<Pixel, 512> p{};
        for (int index = 0; index < 512; ++index)
            p[static_cast<std::size_t>(index)] = decode(index);
        return p;
    }();
    return palette;
}

} // namespace emu::systems::nes
