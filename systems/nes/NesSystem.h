#pragma once

// The Nintendo Entertainment System (NTSC) as an emu::ISystem.
//
// The CPU drives everything: each CPU bus cycle advances the PPU three dots, the APU one
// cycle and the mapper, then updates the CPU's interrupt lines. A frame ends when the PPU
// enters vertical blank.

#include "Apu.h"
#include "Cartridge.h"
#include "Mapper.h"
#include "NesDebugger.h"
#include "Ppu.h"

#include "emu/ISystem.h"
#include "emu/cpu/Mos6502.h"

#include <array>
#include <cstdint>
#include <memory>

namespace emu::systems::nes {

class NesSystem;

// The CPU's view of the machine. Every read/write is one CPU cycle.
struct CpuBus {
    NesSystem* nes = nullptr;
    std::uint8_t read(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);
};

class NesSystem final : public ISystem {
public:
    static constexpr double kFps = 60.0988;              // NTSC: 5.369318 MHz dot clock / 89341.5 dots
    static constexpr std::uint32_t kCpuClock = 1789773; // Hz (21.477272 MHz / 12)
    static constexpr int kSampleRate = 48000;

    // Controller buttons, in the order the controller's shift register reports them.
    enum Button : int { A, B, Select, Start, Up, Down, Left, Right, ButtonCount };

    NesSystem();

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override { return frame_.view(); }
    std::size_t readAudio(std::span<std::int16_t> out) override { return audio_.read(out); }
    void saveState(StateWriter& out) const override;
    void loadState(StateReader& in) override;
    std::span<std::uint8_t> batteryRam() override;
    IDebugger* debugger() override { return &debugger_; }

    // Direct access for tests and (later) the debugger.
    const Cartridge& cartridge() const { return cart_; }
    cpu::Mos6502<CpuBus>& cpu() { return cpu_; }
    Ppu& ppu() { return ppu_; }
    // Reads memory the way the CPU would, but without side effects or time passing.
    std::uint8_t peek(std::uint16_t address);

private:
    friend struct CpuBus;
    friend class NesDebugger;

    std::uint8_t cpuRead(std::uint16_t address);
    void cpuWrite(std::uint16_t address, std::uint8_t value);
    std::uint8_t readMemory(std::uint16_t address);
    void writeMemory(std::uint16_t address, std::uint8_t value);

    void clock();     // one CPU cycle for everything except the CPU
    void tickPpu(int dots);
    void runOamDma();
    void runDmcDma();
    std::uint8_t readController(int port);
    void mixAudio();
    void renderFrame();

    SystemInfo info_;
    Cartridge cart_;
    std::unique_ptr<Mapper> mapper_;
    CpuBus bus_{this};
    cpu::Mos6502<CpuBus> cpu_{bus_, cpu::Mos6502Variant::Ricoh2A03};
    Ppu ppu_;
    Apu apu_;

    std::array<std::uint8_t, 0x800> ram_{};
    std::uint8_t openBus_ = 0;
    std::uint64_t cycles_ = 0; // CPU cycles including DMA stalls
    bool oamDmaPending_ = false;
    std::uint8_t oamDmaPage_ = 0;
    // PPU NMI and mapper IRQ outputs as of the start of the last PPU dot: the CPU sees lines
    // driven in step with the PPU one dot late.
    // Not saved: every CPU cycle ticks the PPU before clock() reads them.
    bool nmiDelayed_ = false;
    bool mapperIrqDelayed_ = false;

    // controllers
    std::array<std::uint8_t, 2> buttons_{}; // current input (bit = Button)
    std::array<std::uint8_t, 2> shift_{};   // controller shift registers
    bool strobe_ = false;

    // audio: box-filter downsampling from the CPU clock to kSampleRate, then a DC blocker
    std::uint32_t audioPhase_ = 0;
    float audioSum_ = 0;
    std::uint32_t audioCount_ = 0;
    float highPassIn_ = 0;
    float highPassOut_ = 0;
    AudioBuffer audio_;

    FrameBuffer frame_;

    DebugControl debug_;
    NesDebugger debugger_{*this};
};

} // namespace emu::systems::nes
