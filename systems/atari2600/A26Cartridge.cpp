#include "A26Cartridge.h"

#include <algorithm>
#include <initializer_list>

namespace emu::systems::atari2600 {

namespace {

constexpr std::size_t KB = 1024;

// Number of times `sig` occurs in `rom` is at least `minHits`.
bool contains(std::span<const std::uint8_t> rom, std::initializer_list<std::uint8_t> sig, int minHits = 1)
{
    int hits = 0;
    if (rom.size() < sig.size())
        return false;
    for (std::size_t i = 0; i + sig.size() <= rom.size(); ++i) {
        if (std::equal(sig.begin(), sig.end(), rom.begin() + static_cast<std::ptrdiff_t>(i)) && ++hits >= minHits)
            return true;
    }
    return false;
}

bool containsAny(std::span<const std::uint8_t> rom, std::initializer_list<std::initializer_list<std::uint8_t>> sigs)
{
    return std::ranges::any_of(sigs, [&](auto sig) { return contains(rom, sig); });
}

// Superchip games leave the RAM area of every bank filled with the same bytes, so the 128-byte
// write port and the 128-byte read port hold identical data.
bool probablySuperchip(std::span<const std::uint8_t> rom)
{
    for (std::size_t bank = 0; bank + 4 * KB <= rom.size(); bank += 4 * KB)
        if (!std::equal(rom.begin() + static_cast<std::ptrdiff_t>(bank), rom.begin() + static_cast<std::ptrdiff_t>(bank + 128),
                        rom.begin() + static_cast<std::ptrdiff_t>(bank + 128)))
            return false;
    return true;
}

bool probablyE0(std::span<const std::uint8_t> rom)
{
    return containsAny(rom, {{0x8D, 0xE0, 0x1F}, {0x8D, 0xE0, 0x5F}, {0x8D, 0xE9, 0xFF}, {0x0C, 0xE0, 0x1F},
                             {0xAD, 0xE0, 0x1F}, {0xAD, 0xE9, 0xFF}, {0xAD, 0xED, 0xFF}, {0xAD, 0xF3, 0xBF}});
}

bool probably3F(std::span<const std::uint8_t> rom) { return contains(rom, {0x85, 0x3F}, 2); } // STA $3F

bool probablyFE(std::span<const std::uint8_t> rom)
{
    return containsAny(rom, {{0x20, 0x00, 0xD0, 0xC6, 0xC5}, {0x20, 0xC3, 0xF8, 0xA5, 0x82}, {0xD0, 0xFB, 0x20, 0x73, 0xFE},
                             {0xD0, 0xFB, 0x20, 0x68, 0xFE}, {0x20, 0x00, 0xF0, 0x84, 0xD6}});
}

bool probablyE7(std::span<const std::uint8_t> rom)
{
    return containsAny(rom, {{0xAD, 0xE2, 0xFF}, {0xAD, 0xE5, 0xFF}, {0xAD, 0xE5, 0x1F}, {0xAD, 0xE7, 0x1F},
                             {0x0C, 0xE7, 0x1F}, {0x8D, 0xE7, 0xFF}, {0x8D, 0xE7, 0x1F}});
}

bool probablyF8(std::span<const std::uint8_t> rom)
{
    return contains(rom, {0x8D, 0xF9, 0x1F}, 2) || contains(rom, {0x8D, 0xF9, 0xFF}, 2); // STA $1FF9 / $FFF9
}

bool halvesEqual(std::span<const std::uint8_t> rom)
{
    const std::size_t half = rom.size() / 2;
    return std::equal(rom.begin(), rom.begin() + static_cast<std::ptrdiff_t>(half), rom.begin() + static_cast<std::ptrdiff_t>(half));
}

} // namespace

const char* Cartridge::name(Type type)
{
    switch (type) {
    case Type::K2: return "2K";
    case Type::K4: return "4K";
    case Type::F8: return "F8";
    case Type::F6: return "F6";
    case Type::F4: return "F4";
    case Type::F8SC: return "F8SC";
    case Type::F6SC: return "F6SC";
    case Type::F4SC: return "F4SC";
    case Type::F0: return "F0";
    case Type::FA: return "FA";
    case Type::FE: return "FE";
    case Type::E0: return "E0";
    case Type::F3F: return "3F";
    case Type::E7: return "E7";
    }
    return "?";
}

bool Cartridge::detect(std::span<const std::uint8_t> rom, Type& type, std::string& error)
{
    const std::size_t size = rom.size();
    if (size == 0) {
        error = "empty ROM";
        return false;
    }
    if (size % 8448 == 0 || size == 6 * KB) {
        error = "Supercharger (AR) images are not supported";
        return false;
    }
    if (size <= 2 * KB || (size == 4 * KB && halvesEqual(rom))) {
        type = Type::K2;
    } else if (size == 4 * KB) {
        type = Type::K4;
    } else if (size == 8 * KB) {
        if (probablySuperchip(rom))
            type = Type::F8SC;
        else if (halvesEqual(rom))
            type = Type::K4;
        else if (probablyE0(rom))
            type = Type::E0;
        else if (probably3F(rom))
            type = Type::F3F;
        else if (probablyFE(rom) && !probablyF8(rom))
            type = Type::FE;
        else
            type = Type::F8;
    } else if (size >= 10 * KB && size <= 10 * KB + 256) {
        error = "DPC cartridges (Pitfall II) are not supported";
        return false;
    } else if (size == 12 * KB) {
        type = probablyE7(rom) ? Type::E7 : Type::FA;
    } else if (size == 16 * KB) {
        type = probablySuperchip(rom) ? Type::F6SC : probablyE7(rom) ? Type::E7 : Type::F6;
    } else if (size == 32 * KB) {
        type = probablySuperchip(rom) ? Type::F4SC : probably3F(rom) ? Type::F3F : Type::F4;
    } else if (size == 64 * KB) {
        type = probably3F(rom) ? Type::F3F : Type::F0;
    } else if (size % (2 * KB) == 0 && size <= 512 * KB && probably3F(rom)) {
        type = Type::F3F;
    } else {
        error = "unsupported cartridge size (" + std::to_string(size) + " bytes)";
        return false;
    }
    return true;
}

bool Cartridge::load(std::span<const std::uint8_t> rom, std::string& error)
{
    Type type{};
    if (!detect(rom, type, error))
        return false;
    type_ = type;
    if (type == Type::K2) {
        // Mirror small images up to 2 KB.
        rom_.resize(2 * KB);
        for (std::size_t i = 0; i < rom_.size(); ++i)
            rom_[i] = rom[i % std::min(rom.size(), 2 * KB)];
    } else {
        rom_.assign(rom.begin(), rom.end());
    }
    switch (type) {
    case Type::F8SC:
    case Type::F6SC:
    case Type::F4SC: ram_.assign(128, 0); break;
    case Type::FA: ram_.assign(256, 0); break;
    case Type::E7: ram_.assign(2 * KB, 0); break;
    default: ram_.clear(); break;
    }
    reset();
    return true;
}

void Cartridge::reset()
{
    slice_ = {};
    ramBank_ = 0;
    lastWasFe_ = false;
    switch (type_) {
    case Type::F8:
    case Type::F6:
    case Type::F4:
    case Type::F8SC:
    case Type::F6SC:
    case Type::F4SC:
    case Type::F0:
    case Type::FA:
        // Start in the last bank, where (by convention) the reset vector leads to start-up code.
        slice_[0] = static_cast<std::uint16_t>(bankCount4K() - 1);
        break;
    case Type::E0: slice_ = {4, 5, 6, 7}; break;
    default: break;
    }
}

void Cartridge::hotspot(std::uint16_t address)
{
    const int a = address & 0x0FFF;
    switch (type_) {
    case Type::F8:
    case Type::F8SC:
        if (a == 0xFF8 || a == 0xFF9)
            slice_[0] = static_cast<std::uint16_t>(a - 0xFF8);
        break;
    case Type::F6:
    case Type::F6SC:
        if (a >= 0xFF6 && a <= 0xFF9)
            slice_[0] = static_cast<std::uint16_t>(a - 0xFF6);
        break;
    case Type::F4:
    case Type::F4SC:
        if (a >= 0xFF4 && a <= 0xFFB)
            slice_[0] = static_cast<std::uint16_t>(a - 0xFF4);
        break;
    case Type::F0:
        if (a == 0xFF0)
            slice_[0] = static_cast<std::uint16_t>((slice_[0] + 1) % bankCount4K());
        break;
    case Type::FA:
        if (a >= 0xFF8 && a <= 0xFFA)
            slice_[0] = static_cast<std::uint16_t>(a - 0xFF8);
        break;
    case Type::E0:
        if (a >= 0xFE0 && a <= 0xFF7)
            slice_[static_cast<std::size_t>((a - 0xFE0) >> 3)] = static_cast<std::uint16_t>(a & 7);
        break;
    case Type::E7: {
        const int banks = static_cast<int>(rom_.size() / (2 * KB));
        if (a >= 0xFE0 && a <= 0xFE6) {
            // Smaller E7 images drop the low bank numbers.
            const int bank = (a - 0xFE0) - (8 - banks);
            if (bank >= 0)
                slice_[0] = static_cast<std::uint16_t>(bank);
        } else if (a == 0xFE7) {
            slice_[0] = 8;
        } else if (a >= 0xFE8 && a <= 0xFEB) {
            ramBank_ = static_cast<std::uint8_t>(a - 0xFE8);
        }
        break;
    }
    default: break;
    }
}

void Cartridge::snoop(std::uint16_t address, std::uint8_t value, bool isWrite)
{
    address &= 0x1FFF;
    if (type_ == Type::FE) {
        if (lastWasFe_)
            slice_[0] = (value & 0x20) ? 0 : 1;
        lastWasFe_ = address == 0x01FE;
    } else if (type_ == Type::F3F && isWrite && address <= 0x3F) {
        slice_[0] = static_cast<std::uint16_t>(value % (rom_.size() / (2 * KB)));
    }
}

long Cartridge::romOffset(std::uint16_t address) const
{
    const std::size_t a = address & 0x0FFF;
    switch (type_) {
    case Type::K2: return static_cast<long>(a & 0x7FF);
    case Type::K4: return static_cast<long>(a);
    case Type::F8SC:
    case Type::F6SC:
    case Type::F4SC:
        if (a < 0x100)
            return -1;
        return static_cast<long>(slice_[0] * 0x1000 + a);
    case Type::FA:
        if (a < 0x200)
            return -1;
        return static_cast<long>(slice_[0] * 0x1000 + a);
    case Type::E0: {
        const std::size_t window = a >> 10;
        return static_cast<long>(slice_[window] * 0x400 + (a & 0x3FF));
    }
    case Type::F3F:
        if (a < 0x800)
            return static_cast<long>(slice_[0] * 0x800 + a);
        return static_cast<long>(rom_.size() - 0x800 + (a - 0x800));
    case Type::E7:
        if (a < 0x800)
            return slice_[0] == 8 ? -1 : static_cast<long>(slice_[0] * 0x800 + a);
        if (a < 0xA00)
            return -1;
        return static_cast<long>(rom_.size() - 0x800 + (a - 0x800));
    default: return static_cast<long>(slice_[0] * 0x1000 + a);
    }
}

std::uint8_t Cartridge::ramRead(std::uint16_t address) const
{
    const std::size_t a = address & 0x0FFF;
    switch (type_) {
    case Type::F8SC:
    case Type::F6SC:
    case Type::F4SC: return ram_[(a - 0x80) & 0x7F];
    case Type::FA: return ram_[(a - 0x100) & 0xFF];
    case Type::E7:
        if (a < 0x800)
            return ram_[(a - 0x400) & 0x3FF];
        return ram_[0x400 + ramBank_ * 0x100u + (a & 0xFF)];
    default: return 0xFF;
    }
}

namespace {
// Write-port range and read-port range of the cartridge RAM at an address, by scheme.
enum class Port { None, Write, Read };

Port ramPort(Cartridge::Type type, std::size_t a, std::uint16_t e7Slice)
{
    switch (type) {
    case Cartridge::Type::F8SC:
    case Cartridge::Type::F6SC:
    case Cartridge::Type::F4SC: return a < 0x80 ? Port::Write : a < 0x100 ? Port::Read : Port::None;
    case Cartridge::Type::FA: return a < 0x100 ? Port::Write : a < 0x200 ? Port::Read : Port::None;
    case Cartridge::Type::E7:
        if (a < 0x800 && e7Slice == 8)
            return a < 0x400 ? Port::Write : Port::Read;
        if (a >= 0x800 && a < 0xA00)
            return a < 0x900 ? Port::Write : Port::Read;
        return Port::None;
    default: return Port::None;
    }
}

std::size_t ramWriteIndex(Cartridge::Type type, std::size_t a, std::uint8_t ramBank)
{
    if (type == Cartridge::Type::E7)
        return a < 0x800 ? (a & 0x3FF) : 0x400 + ramBank * 0x100u + (a & 0xFF);
    return a & (type == Cartridge::Type::FA ? 0xFF : 0x7F);
}

} // namespace

std::uint8_t Cartridge::peek(std::uint16_t address) const
{
    const std::size_t a = address & 0x0FFF;
    switch (ramPort(type_, a, slice_[0])) {
    case Port::Write: return ram_[ramWriteIndex(type_, a, ramBank_)];
    case Port::Read: return ramRead(address);
    case Port::None: break;
    }
    return rom_[static_cast<std::size_t>(romOffset(address))];
}

std::uint8_t Cartridge::read(std::uint16_t address, std::uint8_t bus)
{
    const std::size_t a = address & 0x0FFF;
    switch (ramPort(type_, a, slice_[0])) {
    case Port::Write:
        // Reading the write port puts whatever is on the data bus into the RAM.
        ram_[ramWriteIndex(type_, a, ramBank_)] = bus;
        return bus;
    case Port::Read: return ramRead(address);
    case Port::None: break;
    }
    hotspot(address);
    return rom_[static_cast<std::size_t>(romOffset(address))];
}

void Cartridge::write(std::uint16_t address, std::uint8_t value)
{
    const std::size_t a = address & 0x0FFF;
    if (ramPort(type_, a, slice_[0]) == Port::Write) {
        ram_[ramWriteIndex(type_, a, ramBank_)] = value;
        return;
    }
    hotspot(address);
}

} // namespace emu::systems::atari2600
