#pragma once

// The Sega Master System, Game Gear and SG-1000 (NTSC) as emu::ISystem implementations. They
// are the same machine: a Z80, RAM, a VDP, an SN76489 and a cartridge. The Game Gear adds a
// 12-bit palette, a 160x144 window into the picture, stereo sound and a Start button in place
// of the Pause button. The SG-1000, the Master System's predecessor, has a TMS9918A in place of
// the SMS VDP, 1 KB of RAM and cartridges without a mapper.
//
// Timing: the frame is 262 lines of 228 CPU cycles. The VDP draws each line when it begins;
// between lines the CPU runs instruction by instruction, sampling the VDP's interrupt output
// before each one. The PSG is run lazily, up to the current CPU cycle, whenever it is written
// to and at the end of each frame.
//
// No BIOS is needed: cartridges are started directly, with the VDP registers and stack pointer
// the SMS BIOS would have left. (The SG-1000 has no BIOS.)

#include "SmsDebugger.h"
#include "Vdp.h"

#include "emu/ISystem.h"
#include "emu/cpu/Z80.h"
#include "emu/sound/Sn76489.h"

#include <array>
#include <cstdint>
#include <vector>

namespace emu::systems::sms {

class SmsSystem;

// The Z80's view of the machine.
struct Z80Bus {
    SmsSystem* sms = nullptr;
    std::uint8_t read(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);
    std::uint8_t in(std::uint16_t port);
    void out(std::uint16_t port, std::uint8_t value);
};

class SmsSystem final : public ISystem {
public:
    enum class Model { MasterSystem, GameGear, Sg1000 };
    // None: the SG-1000's plain 48 KB of ROM at $0000-$BFFF, with 8 KB of RAM at $8000 in
    // cartridges of up to 32 KB (a few games, e.g. The Castle, carry it; others ignore it).
    enum class Mapper : std::uint8_t { Sega, Codemasters, None };
    enum Button : int { Up, Down, Left, Right, Button1, Button2, Pause, Reset }; // Pause = Start on GG

    static constexpr std::uint32_t kCpuClock = 3579545; // Hz (NTSC colour burst)
    static constexpr double kFps = double(kCpuClock) / (Vdp::kCyclesPerLine * Vdp::kLinesPerFrame);
    static constexpr int kSampleRate = 48000;
    static constexpr std::size_t kCartRamSize = 0x8000;

    explicit SmsSystem(Model model);

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override { return vdp_.picture(); }
    std::size_t readAudio(std::span<std::int16_t> out) override { return audio_.read(out); }
    void saveState(StateWriter& out) const override;
    void loadState(StateReader& in) override;
    std::span<std::uint8_t> batteryRam() override
    {
        // SG-1000 cartridge RAM is not battery-backed.
        return sg1000() ? std::span<std::uint8_t>{} : std::span<std::uint8_t>{cartRam_};
    }
    int getOption(std::string_view id) const override;
    void setOption(std::string_view id, int choice) override;
    IDebugger* debugger() override { return &debugger_; }

    // For tests and the debugger.
    bool gameGear() const { return model_ == Model::GameGear; }
    bool sg1000() const { return model_ == Model::Sg1000; }
    Mapper mapper() const { return mapper_; }
    cpu::Z80<Z80Bus>& cpu() { return cpu_; }
    Vdp& vdp() { return vdp_; }
    // Reads memory the way the CPU would, without side effects.
    std::uint8_t peek(std::uint16_t address) const;
    // Text written to the SDSC debug console (ports $FC/$FD), used by homebrew and test ROMs.
    const std::string& debugConsole() const { return console_; }

private:
    friend struct Z80Bus;
    friend class SmsDebugger;

    std::uint8_t readMemory(std::uint16_t address) const;
    void writeMemory(std::uint16_t address, std::uint8_t value);
    std::uint8_t readPort(std::uint8_t port);
    void writePort(std::uint8_t port, std::uint8_t value);
    void writeMapper(int index, std::uint8_t value);
    void resetMapper();
    std::uint8_t portA() const;
    std::uint8_t portB() const;
    bool thLevel(int player) const;
    void runPsg();
    // Moves to the next line once the current one has run its course; true when that ended
    // the frame.
    bool endLineIfDue();
    int lineCycle() const { return static_cast<int>(cpu_.cycles - lineStart_); }
    // The SG-1000 has 1 KB of RAM, the others 8 KB; either is mirrored up to $FFFF.
    std::uint16_t ramMask() const { return sg1000() ? 0x03FF : 0x1FFF; }
    bool sgCartRam() const { return mapper_ == Mapper::None && rom_.size() <= 0x8000; }

    Model model_;
    SystemInfo info_;
    Mapper mapper_ = Mapper::Sega;
    std::vector<std::uint8_t> rom_; // padded to a multiple of 16 KB
    std::size_t romBanks_ = 1;

    Z80Bus bus_{this};
    cpu::Z80<Z80Bus> cpu_{bus_};
    Vdp vdp_;
    sound::Sn76489 psg_;

    std::array<std::uint8_t, 0x2000> ram_{};
    std::vector<std::uint8_t> cartRam_ = std::vector<std::uint8_t>(kCartRamSize);
    std::array<std::uint8_t, 3> banks_{0, 1, 2}; // ROM bank in each 16 KB slot
    std::uint8_t ramControl_ = 0;                // Sega mapper $FFFC
    std::uint8_t memControl_ = 0xAB;             // port $3E
    std::uint8_t ioControl_ = 0xFF;              // port $3F
    bool japan_ = false;

    std::array<std::uint64_t, 2> buttons_{};
    std::uint64_t lineStart_ = 0; // CPU cycle at which the current line began
    int line_ = 0;
    bool lineStarted_ = false;
    std::uint64_t psgCycle_ = 0; // CPU cycle up to which the PSG has run

    std::string console_;
    AudioBuffer audio_;
    bool loaded_ = false;

    DebugControl debug_;
    SmsDebugger debugger_{*this};
};

} // namespace emu::systems::sms
