#include "Cartridge.h"

#include <string>

namespace emu::systems::nes {

namespace {

// NES 2.0 ROM size: a 12-bit unit count, or (when the high nibble is $F) an
// exponent-multiplier form 2^E * (2*M + 1).
std::size_t nes2RomSize(std::uint8_t lsb, std::uint8_t msbNibble, std::size_t unit)
{
    if (msbNibble == 0x0F) {
        const unsigned exponent = lsb >> 2;
        const unsigned multiplier = (lsb & 3u) * 2 + 1;
        if (exponent > 30)
            return 0;
        return (std::size_t{1} << exponent) * multiplier;
    }
    return ((std::size_t{msbNibble} << 8) | lsb) * unit;
}

// NES 2.0 RAM size: 64 << shift bytes, 0 for none.
std::size_t nes2RamSize(unsigned shift)
{
    return shift == 0 ? 0 : std::size_t{64} << shift;
}

} // namespace

bool hasINesHeader(std::span<const std::uint8_t> file)
{
    return file.size() >= kINesHeaderSize && file[0] == 'N' && file[1] == 'E' && file[2] == 'S' && file[3] == 0x1A;
}

LoadResult parseINes(std::span<const std::uint8_t> file, Cartridge& out)
{
    if (!hasINesHeader(file))
        return LoadResult::failure("not an iNES file (missing \"NES\\x1A\" header)");

    const std::uint8_t* h = file.data();
    Cartridge cart;
    cart.nes2 = (h[7] & 0x0C) == 0x08;

    cart.mapper = (h[6] >> 4) | (h[7] & 0xF0);
    if (!cart.nes2 && (h[12] | h[13] | h[14] | h[15]) != 0)
        cart.mapper = h[6] >> 4; // old dumping tools wrote junk ("DiskDude!") into bytes 7-15

    cart.battery = h[6] & 0x02;
    const bool trainer = h[6] & 0x04;
    if (h[6] & 0x08)
        cart.mirroring = Mirroring::FourScreen;
    else
        cart.mirroring = (h[6] & 0x01) ? Mirroring::Vertical : Mirroring::Horizontal;

    std::size_t prgSize = 0;
    std::size_t chrSize = 0;
    if (cart.nes2) {
        cart.mapper |= (h[8] & 0x0F) << 8;
        cart.submapper = h[8] >> 4;
        prgSize = nes2RomSize(h[4], h[9] & 0x0F, 16 * 1024);
        chrSize = nes2RomSize(h[5], h[9] >> 4, 8 * 1024);
        cart.prgRamSize = nes2RamSize(h[10] & 0x0F) + nes2RamSize(h[10] >> 4);
        cart.chrRamSize = nes2RamSize(h[11] & 0x0F) + nes2RamSize(h[11] >> 4);
        cart.region = (h[12] & 0x03) == 1 ? Region::Pal : Region::Ntsc;
    } else {
        prgSize = std::size_t{h[4]} * 16 * 1024;
        chrSize = std::size_t{h[5]} * 8 * 1024;
        // iNES 1 rarely states the PRG RAM size; 8 KiB is what boards almost always have.
        cart.prgRamSize = 8 * 1024;
        cart.chrRamSize = chrSize == 0 ? 8 * 1024 : 0;
    }

    if (prgSize == 0)
        return LoadResult::failure("the header declares no PRG ROM");

    std::size_t offset = kINesHeaderSize + (trainer ? 512 : 0);
    if (file.size() < offset + prgSize + chrSize)
        return LoadResult::failure("the file is shorter than its header declares (" + std::to_string(file.size()) +
                                   " bytes, expected " + std::to_string(offset + prgSize + chrSize) + ")");

    cart.prg.assign(file.begin() + static_cast<std::ptrdiff_t>(offset),
                    file.begin() + static_cast<std::ptrdiff_t>(offset + prgSize));
    offset += prgSize;
    cart.chr.assign(file.begin() + static_cast<std::ptrdiff_t>(offset),
                    file.begin() + static_cast<std::ptrdiff_t>(offset + chrSize));

    out = std::move(cart);
    return LoadResult::success();
}

} // namespace emu::systems::nes
