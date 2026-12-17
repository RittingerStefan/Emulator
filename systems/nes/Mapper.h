#pragma once

// Cartridge hardware ("mappers"): PRG/CHR bank switching, nametable mirroring, work RAM and,
// on some boards, an IRQ counter.
//
// The base class implements the common case with fixed-size bank windows: eight 1 KiB CHR
// windows ($0000-$1FFF) and four 8 KiB PRG windows ($8000-$FFFF). A concrete mapper only
// decodes its register writes into bank numbers.

#include "Cartridge.h"

#include "emu/State.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace emu::systems::nes {

class Mapper {
public:
    explicit Mapper(const Cartridge& cart);
    virtual ~Mapper() = default;

    Mapper(const Mapper&) = delete;
    Mapper& operator=(const Mapper&) = delete;

    // Power-on state. `hard` = power cycle (also clears work RAM unless battery-backed).
    virtual void reset(bool hard);

    // CPU accesses to $4020-$FFFF. `openBus` is the value a read returns if nothing drives
    // the data bus.
    virtual std::uint8_t cpuRead(std::uint16_t address, std::uint8_t openBus);
    virtual void cpuWrite(std::uint16_t address, std::uint8_t value);

    // PPU accesses to pattern memory ($0000-$1FFF).
    std::uint8_t chrRead(std::uint16_t address) const { return chr_[chrMap_[(address >> 10) & 7] + (address & 0x3FF)]; }
    void chrWrite(std::uint16_t address, std::uint8_t value)
    {
        if (chrWritable_)
            chr_[chrMap_[(address >> 10) & 7] + (address & 0x3FF)] = value;
    }

    // Every address the PPU puts on its bus, with the PPU's dot counter. Used by mappers that
    // watch address line A12 to count scanlines (MMC3).
    virtual void ppuBus(std::uint16_t /*address*/, std::uint64_t /*dot*/) {}

    // Called once per CPU cycle, for mappers with cycle-based timers.
    virtual void cpuCycle() {}

    // Index into the PPU's 4 KiB of nametable memory for an address in $2000-$3EFF.
    std::uint16_t nametableIndex(std::uint16_t address) const
    {
        return static_cast<std::uint16_t>(ntMap_[(address >> 10) & 3] * 0x400 + (address & 0x3FF));
    }

    bool irq() const { return irq_; }

    // Battery-backed work RAM (empty if the board has none).
    std::span<std::uint8_t> batteryRam();

    void saveState(StateWriter& out) const;
    void loadState(StateReader& in);

    int number() const { return number_; }

    // Debugger access to the cartridge's memories.
    std::span<const std::uint8_t> prgRom() const { return prg_; }
    std::span<std::uint8_t> chrMemory() { return chr_; }
    bool chrIsRam() const { return chrWritable_; }
    std::span<std::uint8_t> prgRam() { return prgRam_; }

    // Creates the mapper for `cart`, or returns nullptr with `error` set if it is unsupported.
    static std::unique_ptr<Mapper> create(const Cartridge& cart, std::string& error);

    // Read by mappers that ignore writes on consecutive CPU cycles (MMC1).
    const std::uint64_t* cpuCycleCounter = nullptr;

protected:
    // Bank selection. Negative bank numbers count from the end (-1 = last bank); numbers
    // past the end wrap, as on hardware with unconnected address lines.
    void mapPrg8k(int slot, int bank);
    void mapPrg16k(int slot, int bank);
    void mapPrg32k(int bank);
    void mapChr1k(int slot, int bank);
    void mapChr2k(int slot, int bank);
    void mapChr4k(int slot, int bank);
    void mapChr8k(int bank);
    void setMirroring(Mirroring mirroring);

    std::size_t prgSize() const { return prg_.size(); }
    std::size_t chrSize() const { return chr_.size(); }

    // Mapper-specific registers; called by saveState / loadState after the common state.
    virtual void saveRegisters(StateWriter&) const {}
    virtual void loadRegisters(StateReader&) {}

    bool irq_ = false;
    bool prgRamEnabled_ = true;
    int number_ = 0;

private:
    std::vector<std::uint8_t> prg_;
    std::vector<std::uint8_t> chr_; // CHR ROM, or CHR RAM
    std::vector<std::uint8_t> prgRam_;
    bool chrWritable_ = false;
    bool battery_ = false;
    Mirroring mirroring_ = Mirroring::Horizontal;
    std::array<std::uint32_t, 4> prgMap_{}; // byte offsets of the 8 KiB windows at $8000-$FFFF
    std::array<std::uint32_t, 8> chrMap_{}; // byte offsets of the 1 KiB windows at $0000-$1FFF
    std::array<std::uint8_t, 4> ntMap_{};   // 1 KiB nametable page for $2000/$2400/$2800/$2C00
};

} // namespace emu::systems::nes
