#pragma once

// The NES does not output RGB: the PPU generates an NTSC signal directly. Instead of shipping
// a captured palette, the 512 colours (64 colours x 8 emphasis combinations) are computed by
// decoding the 2C02's square-wave signal levels, following the model on the NESdev Wiki
// ("NTSC video", after Bisqwit's palette generator).

#include "emu/Video.h"

#include <array>

namespace emu::systems::nes {

// Indexed by (emphasis << 6) | colour, as stored in Ppu::pixels().
const std::array<Pixel, 512>& ntscPalette();

} // namespace emu::systems::nes
