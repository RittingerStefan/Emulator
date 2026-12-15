#pragma once

// NES cartridge images: the iNES and NES 2.0 file formats.
// Reference: NESdev Wiki, "INES" and "NES 2.0".

#include "emu/ISystem.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::systems::nes {

enum class Mirroring : std::uint8_t {
    Horizontal,  // $2000 = $2400, $2800 = $2C00 (vertical scrolling games)
    Vertical,    // $2000 = $2800, $2400 = $2C00 (horizontal scrolling games)
    SingleLower, // all four nametables show the first 1 KiB page
    SingleUpper, // ... the second page
    FourScreen,  // extra VRAM on the cartridge
};

enum class Region : std::uint8_t {
    Ntsc,
    Pal,
};

struct Cartridge {
    int mapper = 0;
    int submapper = 0;
    bool nes2 = false;
    std::vector<std::uint8_t> prg;
    std::vector<std::uint8_t> chr; // empty when the board has CHR RAM instead
    std::size_t chrRamSize = 0;
    std::size_t prgRamSize = 0;    // work RAM at $6000-$7FFF (volatile + battery-backed)
    bool battery = false;          // PRG RAM is battery-backed (save games)
    Mirroring mirroring = Mirroring::Horizontal;
    Region region = Region::Ntsc;
};

constexpr std::size_t kINesHeaderSize = 16;

bool hasINesHeader(std::span<const std::uint8_t> file);

// Parses an iNES / NES 2.0 image into `out`.
LoadResult parseINes(std::span<const std::uint8_t> file, Cartridge& out);

} // namespace emu::systems::nes
