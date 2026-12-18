#include "emu/sound/Sn76489.h"

#include <algorithm>
#include <cmath>

namespace emu::sound {

namespace {

// Output level for each attenuation value: 2 dB per step, 15 = silent. Four channels at full
// volume use the whole 16-bit range.
constexpr std::array<std::int32_t, 16> kVolume = {
    8191, 6507, 5168, 4105, 3261, 2590, 2057, 1634, 1298, 1031, 819, 650, 516, 410, 326, 0,
};

} // namespace

void Sn76489::reset()
{
    tone_ = {};
    noise_ = {};
    volume_ = {0x0F, 0x0F, 0x0F, 0x0F};
    latch_ = 0;
    stereo_ = 0xFF;
    cycleRemainder_ = 0;
    phase_ = 0;
    ticksInSample_ = 0;
    sumLeft_ = sumRight_ = 0;
    highPassInL_ = highPassOutL_ = highPassInR_ = highPassOutR_ = 0;
}

void Sn76489::write(std::uint8_t value)
{
    if (value & 0x80)
        latch_ = (value >> 4) & 7; // channel (bits 6-5) * 2 + type (bit 4)
    const int channel = latch_ >> 1;
    const bool isVolume = latch_ & 1;

    if (isVolume) {
        volume_[static_cast<std::size_t>(channel)] = value & 0x0F;
        return;
    }
    if (channel == 3) {
        // Both latch and data bytes update the noise register and reset the shift register.
        noise_.control = value & 0x07;
        noise_.lfsr = 0x8000;
        return;
    }
    Tone& t = tone_[static_cast<std::size_t>(channel)];
    if (value & 0x80)
        t.period = static_cast<std::uint16_t>((t.period & 0x3F0) | (value & 0x0F));
    else
        t.period = static_cast<std::uint16_t>((t.period & 0x00F) | ((value & 0x3F) << 4));
}

void Sn76489::tick()
{
    for (auto& t : tone_) {
        if (t.counter > 0)
            --t.counter;
        if (t.counter == 0) {
            t.counter = t.period;
            // Period 0 holds the output high: games play samples by switching the volume of
            // such a channel.
            t.high = t.period == 0 ? true : !t.high;
        }
    }

    if (noise_.counter > 0)
        --noise_.counter;
    if (noise_.counter == 0) {
        static constexpr std::uint16_t kRates[3] = {0x10, 0x20, 0x40};
        const int rate = noise_.control & 3;
        noise_.counter = rate == 3 ? tone_[2].period : kRates[rate];
        noise_.flipFlop = !noise_.flipFlop;
        if (noise_.flipFlop) { // the shift register advances on the rising edge
            const std::uint16_t bit =
                (noise_.control & 4) ? static_cast<std::uint16_t>((noise_.lfsr ^ (noise_.lfsr >> 3)) & 1)
                                     : static_cast<std::uint16_t>(noise_.lfsr & 1);
            noise_.lfsr = static_cast<std::uint16_t>((noise_.lfsr >> 1) | (bit << 15));
        }
    }
}

void Sn76489::run(std::uint64_t cpuCycles, AudioBuffer& out)
{
    std::uint64_t total = cpuCycles + cycleRemainder_;
    std::uint64_t ticks = total / 16;
    cycleRemainder_ = static_cast<std::uint8_t>(total % 16);

    const std::uint32_t tickRate = config_.cpuClock; // per 16 PSG ticks; compared against rate * 16
    const auto step = static_cast<std::uint32_t>(config_.sampleRate) * 16u;

    while (ticks-- > 0) {
        tick();
        std::int32_t left = 0;
        std::int32_t right = 0;
        for (int c = 0; c < 4; ++c) {
            const bool high = c < 3 ? tone_[static_cast<std::size_t>(c)].high : (noise_.lfsr & 1) != 0;
            const std::int32_t level = kVolume[volume_[static_cast<std::size_t>(c)]];
            const std::int32_t v = high ? level : -level;
            if (stereo_ & (0x10 << c))
                left += v;
            if (stereo_ & (0x01 << c))
                right += v;
        }
        sumLeft_ += left;
        sumRight_ += right;
        ++ticksInSample_;
        phase_ += step;
        if (phase_ >= tickRate) {
            phase_ -= tickRate;
            emitSample(out);
        }
    }
}

void Sn76489::emitSample(AudioBuffer& out)
{
    const auto n = static_cast<float>(std::max<std::uint32_t>(ticksInSample_, 1));
    const float left = static_cast<float>(sumLeft_) / n;
    const float right = static_cast<float>(sumRight_) / n;
    sumLeft_ = sumRight_ = 0;
    ticksInSample_ = 0;

    // First-order high-pass at ~37 Hz (DC blocker).
    constexpr float kAlpha = 0.9952f;
    highPassOutL_ = kAlpha * (highPassOutL_ + left - highPassInL_);
    highPassInL_ = left;
    highPassOutR_ = kAlpha * (highPassOutR_ + right - highPassInR_);
    highPassInR_ = right;

    const auto clamp = [](float v) {
        return static_cast<std::int16_t>(std::lround(std::clamp(v, -32768.0f, 32767.0f)));
    };
    if (config_.stereo)
        out.push(clamp(highPassOutL_), clamp(highPassOutR_));
    else
        out.push(clamp((highPassOutL_ + highPassOutR_) * 0.5f));
}

} // namespace emu::sound
