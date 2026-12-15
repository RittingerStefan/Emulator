// The supported cartridge boards. Together they cover most of the licensed NES library.
// Reference: NESdev Wiki mapper pages.

#include "Mapper.h"

#include <array>

namespace emu::systems::nes {

namespace {

// Mapper 0: no bank switching. 16 or 32 KiB PRG, 8 KiB CHR.
class Nrom final : public Mapper {
public:
    using Mapper::Mapper;
};

// Mapper 1: Nintendo MMC1 (SxROM). Registers are loaded one bit at a time through a
// 5-bit shift register.
class Mmc1 final : public Mapper {
public:
    using Mapper::Mapper;

    void reset(bool hard) override
    {
        Mapper::reset(hard);
        shift_ = kShiftEmpty;
        control_ = 0x0C; // PRG mode 3: last bank fixed at $C000
        chr0_ = chr1_ = prg_ = 0;
        lastWriteCycle_ = ~0ull - 1;
        update();
    }

    void cpuWrite(std::uint16_t address, std::uint8_t value) override
    {
        if (address < 0x8000) {
            Mapper::cpuWrite(address, value);
            return;
        }
        // The MMC1 ignores a write on the cycle right after another one: the dummy write of
        // a read-modify-write instruction is the only one that counts.
        const std::uint64_t cycle = cpuCycleCounter ? *cpuCycleCounter : 0;
        const bool consecutive = cpuCycleCounter && cycle == lastWriteCycle_ + 1;
        lastWriteCycle_ = cycle;
        if (consecutive)
            return;

        if (value & 0x80) {
            shift_ = kShiftEmpty;
            control_ |= 0x0C;
            update();
            return;
        }
        const bool complete = shift_ & 1;
        shift_ = static_cast<std::uint8_t>((shift_ >> 1) | ((value & 1) << 4));
        if (!complete)
            return;
        switch ((address >> 13) & 3) {
        case 0: control_ = shift_; break;
        case 1: chr0_ = shift_; break;
        case 2: chr1_ = shift_; break;
        case 3: prg_ = shift_; break;
        }
        shift_ = kShiftEmpty;
        update();
    }

protected:
    void saveRegisters(StateWriter& out) const override { regs(*this, out); }
    void loadRegisters(StateReader& in) override
    {
        regs(*this, in);
        update();
    }

private:
    static constexpr std::uint8_t kShiftEmpty = 0x10; // marker bit: shifts out after 5 writes

    template <class Self, class Archive>
    static void regs(Self& self, Archive& ar)
    {
        ar.io(self.shift_);
        ar.io(self.control_);
        ar.io(self.chr0_);
        ar.io(self.chr1_);
        ar.io(self.prg_);
        ar.io(self.lastWriteCycle_);
    }

    void update()
    {
        static constexpr std::array<Mirroring, 4> kMirroring = {Mirroring::SingleLower, Mirroring::SingleUpper,
                                                                Mirroring::Vertical, Mirroring::Horizontal};
        setMirroring(kMirroring[control_ & 3]);

        if (control_ & 0x10) {
            mapChr4k(0, chr0_);
            mapChr4k(1, chr1_);
        } else {
            mapChr8k(chr0_ >> 1);
        }

        // SUROM / SXROM (512 KiB PRG): CHR register bit 4 selects the 256 KiB half.
        const int outer = prgSize() > 256 * 1024 ? (chr0_ & 0x10) : 0;
        const int bank = prg_ & 0x0F;
        switch ((control_ >> 2) & 3) {
        case 0:
        case 1: // 32 KiB
            mapPrg16k(0, outer | (bank & ~1));
            mapPrg16k(1, outer | bank | 1);
            break;
        case 2: // first bank fixed at $8000
            mapPrg16k(0, outer);
            mapPrg16k(1, outer | bank);
            break;
        case 3: // last bank fixed at $C000
            mapPrg16k(0, outer | bank);
            mapPrg16k(1, outer | 0x0F);
            break;
        }
        prgRamEnabled_ = !(prg_ & 0x10);
    }

    std::uint8_t shift_ = kShiftEmpty;
    std::uint8_t control_ = 0x0C;
    std::uint8_t chr0_ = 0;
    std::uint8_t chr1_ = 0;
    std::uint8_t prg_ = 0;
    std::uint64_t lastWriteCycle_ = 0;
};

// Mapper 2: UxROM. Switchable 16 KiB at $8000, last bank fixed at $C000, CHR RAM.
class Uxrom final : public Mapper {
public:
    using Mapper::Mapper;

    void reset(bool hard) override
    {
        Mapper::reset(hard);
        mapPrg16k(0, 0);
        mapPrg16k(1, -1);
    }

    void cpuWrite(std::uint16_t address, std::uint8_t value) override
    {
        if (address >= 0x8000)
            mapPrg16k(0, value);
        else
            Mapper::cpuWrite(address, value);
    }
};

// Mapper 3: CNROM. Fixed PRG, switchable 8 KiB CHR.
class Cnrom final : public Mapper {
public:
    using Mapper::Mapper;

    void reset(bool hard) override
    {
        Mapper::reset(hard);
        mapChr8k(0);
    }

    void cpuWrite(std::uint16_t address, std::uint8_t value) override
    {
        if (address >= 0x8000)
            mapChr8k(value);
        else
            Mapper::cpuWrite(address, value);
    }
};

// Mapper 4: Nintendo MMC3 (TxROM). 8 KiB PRG and 1/2 KiB CHR banks, and a scanline counter
// clocked by rising edges of PPU address line A12.
class Mmc3 final : public Mapper {
public:
    explicit Mmc3(const Cartridge& cart) : Mapper(cart), fourScreen_(cart.mirroring == Mirroring::FourScreen) {}

    void reset(bool hard) override
    {
        Mapper::reset(hard);
        bankSelect_ = 0;
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        latch_ = counter_ = 0;
        reload_ = irqEnabled_ = false;
        a12_ = false;
        a12LowSince_ = 0;
        update();
    }

    void cpuWrite(std::uint16_t address, std::uint8_t value) override
    {
        if (address < 0x8000) {
            Mapper::cpuWrite(address, value);
            return;
        }
        switch (address & 0xE001) {
        case 0x8000: bankSelect_ = value; break;
        case 0x8001: banks_[bankSelect_ & 7] = value; break;
        case 0xA000:
            if (!fourScreen_)
                setMirroring((value & 1) ? Mirroring::Horizontal : Mirroring::Vertical);
            break;
        case 0xA001: break; // PRG RAM protect: ignored, like most emulators (MMC6 compatibility)
        case 0xC000: latch_ = value; break;
        case 0xC001:
            counter_ = 0;
            reload_ = true;
            break;
        case 0xE000:
            irqEnabled_ = false;
            irq_ = false;
            break;
        case 0xE001: irqEnabled_ = true; break;
        }
        update();
    }

    void ppuBus(std::uint16_t address, std::uint64_t dot) override
    {
        const bool a12 = address & 0x1000;
        // The counter is clocked by a rising edge after A12 has been low for a while; the
        // short dips during sprite fetches are filtered out (about 3 CPU cycles).
        if (a12 && !a12_ && dot - a12LowSince_ >= 9)
            clockCounter();
        if (!a12 && a12_)
            a12LowSince_ = dot;
        a12_ = a12;
    }

protected:
    void saveRegisters(StateWriter& out) const override { regs(*this, out); }
    void loadRegisters(StateReader& in) override
    {
        regs(*this, in);
        update();
    }

private:
    template <class Self, class Archive>
    static void regs(Self& self, Archive& ar)
    {
        ar.io(self.bankSelect_);
        ar.io(self.banks_);
        ar.io(self.latch_);
        ar.io(self.counter_);
        ar.io(self.reload_);
        ar.io(self.irqEnabled_);
        ar.io(self.a12_);
        ar.io(self.a12LowSince_);
    }

    void clockCounter()
    {
        if (counter_ == 0 || reload_) {
            counter_ = latch_;
            reload_ = false;
        } else {
            --counter_;
        }
        if (counter_ == 0 && irqEnabled_)
            irq_ = true;
    }

    void update()
    {
        if (bankSelect_ & 0x40) {
            mapPrg8k(0, -2);
            mapPrg8k(2, banks_[6]);
        } else {
            mapPrg8k(0, banks_[6]);
            mapPrg8k(2, -2);
        }
        mapPrg8k(1, banks_[7]);
        mapPrg8k(3, -1);

        const int inv = (bankSelect_ & 0x80) ? 4 : 0; // swaps the 2 KiB and 1 KiB halves
        mapChr1k(0 ^ inv, banks_[0] & 0xFE);
        mapChr1k(1 ^ inv, banks_[0] | 0x01);
        mapChr1k(2 ^ inv, banks_[1] & 0xFE);
        mapChr1k(3 ^ inv, banks_[1] | 0x01);
        for (int i = 0; i < 4; ++i)
            mapChr1k((4 + i) ^ inv, banks_[static_cast<std::size_t>(2 + i)]);
    }

    bool fourScreen_;
    std::uint8_t bankSelect_ = 0;
    std::array<std::uint8_t, 8> banks_{};
    std::uint8_t latch_ = 0;
    std::uint8_t counter_ = 0;
    bool reload_ = false;
    bool irqEnabled_ = false;
    bool a12_ = false;
    std::uint64_t a12LowSince_ = 0;
};

// Mapper 7: AxROM. Switchable 32 KiB PRG, single-screen mirroring selected by bit 4.
class Axrom final : public Mapper {
public:
    using Mapper::Mapper;

    void reset(bool hard) override
    {
        Mapper::reset(hard);
        mapPrg32k(0);
        setMirroring(Mirroring::SingleLower);
    }

    void cpuWrite(std::uint16_t address, std::uint8_t value) override
    {
        if (address < 0x8000) {
            Mapper::cpuWrite(address, value);
            return;
        }
        mapPrg32k(value & 0x0F);
        setMirroring((value & 0x10) ? Mirroring::SingleUpper : Mirroring::SingleLower);
    }
};

} // namespace

std::unique_ptr<Mapper> Mapper::create(const Cartridge& cart, std::string& error)
{
    switch (cart.mapper) {
    case 0: return std::make_unique<Nrom>(cart);
    case 1: return std::make_unique<Mmc1>(cart);
    case 2: return std::make_unique<Uxrom>(cart);
    case 3: return std::make_unique<Cnrom>(cart);
    case 4: return std::make_unique<Mmc3>(cart);
    case 7: return std::make_unique<Axrom>(cart);
    default:
        error = "mapper " + std::to_string(cart.mapper) + " is not supported yet";
        return nullptr;
    }
}

} // namespace emu::systems::nes
