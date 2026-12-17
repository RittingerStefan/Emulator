#pragma once

// CHIP-8 as an emu::ISystem: runs a configurable number of instructions per 60 Hz frame,
// ticks the timers, renders the 64x32 display and generates the beeper tone.

#include "Chip8Debugger.h"
#include "Machine.h"

#include "emu/ISystem.h"

#include <cstdint>
#include <vector>

namespace emu::systems::chip8 {

class Chip8System final : public ISystem {
public:
    static constexpr double kFps = 60.0;
    static constexpr int kSampleRate = 48000;
    static constexpr int kToneHz = 440;

    enum Profile : int { CosmacVip, Modern, ProfileCount };

    Chip8System();

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override { return frame_.view(); }
    std::size_t readAudio(std::span<std::int16_t> out) override { return audio_.read(out); }
    void saveState(StateWriter& out) const override { serialize(*this, out); }
    void loadState(StateReader& in) override;
    int getOption(std::string_view id) const override;
    void setOption(std::string_view id, int choice) override;
    IDebugger* debugger() override { return &debugger_; }

    int instructionsPerFrame() const;

    // Direct access for tests and (later) the debugger.
    Machine& machine() { return machine_; }
    const Machine& machine() const { return machine_; }

private:
    friend class Chip8Debugger;

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("chip8");
        Machine::serialize(self.machine_, ar);
        ar.io(self.profile_);
        ar.io(self.speed_);
        ar.io(self.tonePhase_);
        ar.io(self.seed_);
        ar.io(self.executed_);
    }

    void render();
    void generateAudio(bool soundOn);

    SystemInfo info_;
    Machine machine_;
    std::vector<std::uint8_t> rom_;
    std::uint64_t seed_ = 0;
    std::int32_t profile_ = CosmacVip;
    std::int32_t speed_ = 0;      // index into kSpeeds (set in the constructor)
    std::uint32_t tonePhase_ = 0; // 16.16 fixed point
    std::int32_t executed_ = 0;   // instructions already run in this frame (a breakpoint may stop mid-frame)
    FrameBuffer frame_;
    AudioBuffer audio_;
    DebugControl debug_;
    Chip8Debugger debugger_{*this};
};

} // namespace emu::systems::chip8
