#include "Mapper.h"

#include <algorithm>

namespace emu::systems::nes {

namespace {

// Wraps a (possibly negative) bank number into [0, count).
std::uint32_t wrapBank(int bank, std::size_t count)
{
    const auto n = static_cast<long long>(count);
    return static_cast<std::uint32_t>(((bank % n) + n) % n);
}

} // namespace

Mapper::Mapper(const Cartridge& cart)
    : number_(cart.mapper), prg_(cart.prg), chr_(cart.chr), battery_(cart.battery), mirroring_(cart.mirroring)
{
    if (chr_.empty()) {
        chr_.assign(std::max<std::size_t>(cart.chrRamSize, 8 * 1024), 0);
        chrWritable_ = true;
    }
    prgRam_.assign(cart.prgRamSize, 0);
    setMirroring(cart.mirroring);
    mapPrg16k(0, 0);
    mapPrg16k(1, -1);
    mapChr8k(0);
}

void Mapper::reset(bool hard)
{
    if (hard && !battery_)
        std::fill(prgRam_.begin(), prgRam_.end(), std::uint8_t{0});
    irq_ = false;
    prgRamEnabled_ = true;
}

std::uint8_t Mapper::cpuRead(std::uint16_t address, std::uint8_t openBus)
{
    if (address >= 0x8000)
        return prg_[prgMap_[(address >> 13) & 3] + (address & 0x1FFF)];
    if (address >= 0x6000 && !prgRam_.empty() && prgRamEnabled_)
        return prgRam_[(address - 0x6000u) % prgRam_.size()];
    return openBus;
}

void Mapper::cpuWrite(std::uint16_t address, std::uint8_t value)
{
    if (address >= 0x6000 && address < 0x8000 && !prgRam_.empty() && prgRamEnabled_)
        prgRam_[(address - 0x6000u) % prgRam_.size()] = value;
}

std::span<std::uint8_t> Mapper::batteryRam()
{
    if (!battery_)
        return {};
    return prgRam_;
}

void Mapper::mapPrg8k(int slot, int bank)
{
    prgMap_[static_cast<std::size_t>(slot & 3)] = wrapBank(bank, prg_.size() / 0x2000) * 0x2000;
}

void Mapper::mapPrg16k(int slot, int bank)
{
    const std::uint32_t base = wrapBank(bank, std::max<std::size_t>(prg_.size() / 0x4000, 1)) * 0x4000;
    prgMap_[static_cast<std::size_t>((slot & 1) * 2)] = base % static_cast<std::uint32_t>(prg_.size());
    prgMap_[static_cast<std::size_t>((slot & 1) * 2 + 1)] = (base + 0x2000) % static_cast<std::uint32_t>(prg_.size());
}

void Mapper::mapPrg32k(int bank)
{
    const std::uint32_t base = wrapBank(bank, std::max<std::size_t>(prg_.size() / 0x8000, 1)) * 0x8000;
    for (std::uint32_t i = 0; i < 4; ++i)
        prgMap_[i] = (base + i * 0x2000) % static_cast<std::uint32_t>(prg_.size());
}

void Mapper::mapChr1k(int slot, int bank)
{
    chrMap_[static_cast<std::size_t>(slot & 7)] = wrapBank(bank, chr_.size() / 0x400) * 0x400;
}

void Mapper::mapChr2k(int slot, int bank)
{
    mapChr1k(slot * 2, bank * 2);
    mapChr1k(slot * 2 + 1, bank * 2 + 1);
}

void Mapper::mapChr4k(int slot, int bank)
{
    for (int i = 0; i < 4; ++i)
        mapChr1k(slot * 4 + i, bank * 4 + i);
}

void Mapper::mapChr8k(int bank)
{
    for (int i = 0; i < 8; ++i)
        mapChr1k(i, bank * 8 + i);
}

void Mapper::setMirroring(Mirroring mirroring)
{
    mirroring_ = mirroring;
    switch (mirroring) {
    case Mirroring::Horizontal: ntMap_ = {0, 0, 1, 1}; break;
    case Mirroring::Vertical: ntMap_ = {0, 1, 0, 1}; break;
    case Mirroring::SingleLower: ntMap_ = {0, 0, 0, 0}; break;
    case Mirroring::SingleUpper: ntMap_ = {1, 1, 1, 1}; break;
    case Mirroring::FourScreen: ntMap_ = {0, 1, 2, 3}; break;
    }
}

void Mapper::saveState(StateWriter& out) const
{
    out.section("nes.mapper");
    out.io(prgRam_);
    if (chrWritable_)
        out.io(chr_);
    out.io(prgMap_);
    out.io(chrMap_);
    out.io(mirroring_);
    out.io(irq_);
    out.io(prgRamEnabled_);
    saveRegisters(out);
}

void Mapper::loadState(StateReader& in)
{
    in.section("nes.mapper");
    const std::size_t prgRamSize = prgRam_.size();
    const std::size_t chrSize = chr_.size();
    in.io(prgRam_);
    if (chrWritable_)
        in.io(chr_);
    in.io(prgMap_);
    in.io(chrMap_);
    Mirroring mirroring{};
    in.io(mirroring);
    in.io(irq_);
    in.io(prgRamEnabled_);

    const bool valid = prgRam_.size() == prgRamSize && chr_.size() == chrSize &&
                       std::all_of(prgMap_.begin(), prgMap_.end(), [&](auto o) { return o + 0x2000 <= prg_.size(); }) &&
                       std::all_of(chrMap_.begin(), chrMap_.end(), [&](auto o) { return o + 0x400 <= chr_.size(); }) &&
                       mirroring <= Mirroring::FourScreen;
    if (!valid)
        throw StateError("nes: the save state does not match this cartridge");
    setMirroring(mirroring);
    loadRegisters(in);
}

} // namespace emu::systems::nes
