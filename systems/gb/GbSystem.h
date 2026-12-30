#pragma once


#include "emu/ISystem.h"
#include "GbPpu.h"

namespace emu::systems::gb {
class GbSystem;

class GbSystem final : public ISystem {
  public:
    enum Button : int {Up, Down, Left, Right, A, B, Select, Start};

    static constexpr std::uint32_t kCpuClock = 4194304; // Hz
    static constexpr double kFps = double(kCpuClock) / (GbPpu::kLines * GbPpu::kDotsPerLine);
    static constexpr int kSampleRate = 48000; // Hz

    GbSystem();

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override { return frame_.view(); }
    std::size_t readAudio(std::span<std::int16_t> out) override { return audio_.read(out); }
    void saveState(StateWriter& out) const override;
    void loadState(StateReader& in) override;

  private:
    SystemInfo info_;
     std::vector<std::uint8_t> rom_;
     InputState input_;

    FrameBuffer frame_;

    AudioBuffer audio_;
};
}