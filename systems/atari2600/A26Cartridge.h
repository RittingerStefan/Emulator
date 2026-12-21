#pragma once

// Atari 2600 cartridges. The 6507 sees only 4 KB of cartridge space ($1000-$1FFF), so larger
// games switch banks; on the 2600 that is done by touching "hotspot" addresses (any read or
// write), or by snooping the bus for particular accesses. Supported schemes:
//
//   2K, 4K   plain ROM (2K mirrored)
//   F8 F6 F4 Atari: 8 / 16 / 32 KB in 4 KB banks, hotspots $1FF8-9 / $1FF6-9 / $1FF4-B
//   F8SC...  the same with a 128-byte Superchip RAM (write $1000-$107F, read $1080-$10FF)
//   F0       Megaboy: 64 KB, each access to $1FF0 selects the next bank
//   FA       CBS RAM Plus: 12 KB, hotspots $1FF8-A, 256 bytes RAM (write $1000, read $1100)
//   FE       Activision: 8 KB; after an access to $01FE (JSR/RTS stack traffic) the next data
//            byte's bit 5 picks the bank (1 = first, 0 = second)
//   E0       Parker Brothers: 8 KB in 1 KB slices; $1FE0-7 / $1FE8-F / $1FF0-7 map the first
//            three 1 KB windows, the last window always shows the last slice
//   3F       Tigervision: writes to $00-$3F select the 2 KB bank at $1000; $1800 is fixed
//   E7       M Network: 2 KB banks at $1000 ($1FE0-6), or 1 KB RAM there ($1FE7); a 256-byte
//            RAM window at $1800 ($1FE8-B); $1A00-$1FFF fixed to the last bank
//
// Detection follows the size and signature rules Stella uses (CartDetector.cxx).

#include "emu/State.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace emu::systems::atari2600 {

class Cartridge {
public:
    enum class Type : std::uint8_t { K2, K4, F8, F6, F4, F8SC, F6SC, F4SC, F0, FA, FE, E0, F3F, E7 };

    // Picks the scheme for an image, or returns false (with a reason) for unsupported ones.
    static bool detect(std::span<const std::uint8_t> rom, Type& type, std::string& error);
    static const char* name(Type type);

    bool load(std::span<const std::uint8_t> rom, std::string& error);
    // Power-on / reset: the start banks.
    void reset();

    // Cartridge space ($1000-$1FFF; A12 set). Both trigger hotspots.
    std::uint8_t read(std::uint16_t address, std::uint8_t bus);
    void write(std::uint16_t address, std::uint8_t value);
    // Every bus access, cartridge space or not (for 3F and FE).
    void snoop(std::uint16_t address, std::uint8_t value, bool isWrite);
    // Reads without side effects.
    std::uint8_t peek(std::uint16_t address) const;

    Type type() const { return type_; }
    std::size_t romSize() const { return rom_.size(); }
    std::span<const std::uint8_t> rom() const { return rom_; }
    std::span<std::uint8_t> ram() { return ram_; }
    std::span<const std::uint8_t> ram() const { return ram_; }
    // ROM offset shown at a cartridge address (for the debugger), or -1 for RAM.
    long romOffset(std::uint16_t address) const;
    // Bank selection registers, for the debugger: the 4 KB bank, or the slices / 2 KB banks.
    std::array<std::uint16_t, 4> banks() const { return slice_; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("a26cart");
        ar.io(self.slice_);
        ar.io(self.ram_);
        ar.io(self.ramBank_);
        ar.io(self.lastWasFe_);
    }

private:
    void hotspot(std::uint16_t address);
    std::size_t bankCount4K() const { return rom_.size() / 0x1000; }
    std::uint8_t ramRead(std::uint16_t address) const;

    Type type_ = Type::K4;
    std::vector<std::uint8_t> rom_;
    std::vector<std::uint8_t> ram_;
    // Bank state. For 4 KB schemes slice_[0] is the bank; E0 uses four 1 KB slices; 3F and
    // E7 keep the 2 KB bank at $1000 in slice_[0] (E7: 8 = RAM).
    std::array<std::uint16_t, 4> slice_{};
    std::uint8_t ramBank_ = 0; // E7: the 256-byte RAM window at $1800
    bool lastWasFe_ = false;
};

} // namespace emu::systems::atari2600
