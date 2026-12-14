#pragma once

// Test card: a tiny fake "system" used during development to exercise the whole pipeline
// (video, audio, input, save states, battery RAM) before any real platform exists.
//
//  - scrolling colour bars and a frame counter bar prove video and timing
//  - the D-pad moves a square, A plays a tone (B raises the pitch), Start re-centres
//  - the number of A presses is kept in "battery RAM" and shown as a bar at the bottom
//  - an optional .tcard "ROM" seeds the colour palette, exercising ROM loading/detection

#include "emu/ISystem.h"

#include <array>
#include <cstdint>

namespace emu::systems::testcard {

class TestCard final : public ISystem {
public:
    enum Button : std::size_t { Up, Down, Left, Right, A, B, Start, Select, ButtonCount };

    static constexpr int kWidth = 256;
    static constexpr int kHeight = 240;
    static constexpr int kSampleRate = 48000;
    static constexpr double kFps = 60.0;

    TestCard();

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override { return frame_.view(); }
    std::size_t readAudio(std::span<std::int16_t> out) override { return audio_.read(out); }
    void saveState(StateWriter& out) const override { serialize(*this, out); }
    void loadState(StateReader& in) override
    {
        serialize(*this, in);
        render(); // so frame() reflects the loaded state immediately
    }
    std::span<std::uint8_t> batteryRam() override { return battery_; }

private:
    struct State {
        std::uint64_t frameCount = 0;
        std::int32_t cursorX = kWidth / 2;
        std::int32_t cursorY = kHeight / 2;
        std::uint32_t tonePhase = 0;       // 16.16 fixed-point phase accumulator
        std::uint64_t previousButtons = 0; // for edge detection
    };

    // One function for both directions: Self is `const TestCard` when saving and `TestCard`
    // when loading. Fields are listed individually so struct padding never ends up in a state.
    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("testcard");
        ar.io(self.state_.frameCount);
        ar.io(self.state_.cursorX);
        ar.io(self.state_.cursorY);
        ar.io(self.state_.tonePhase);
        ar.io(self.state_.previousButtons);
        ar.io(self.input_.buttons);
        ar.io(self.input_.axes);
        ar.io(self.battery_);
    }

    void render();
    void generateAudio();
    std::uint32_t pressCount() const;
    void setPressCount(std::uint32_t count);

    SystemInfo info_;
    std::uint64_t paletteSeed_ = 0;
    State state_;
    InputState input_;
    std::array<std::uint8_t, 8> battery_{};
    FrameBuffer frame_;
    AudioBuffer audio_;
};

} // namespace emu::systems::testcard
