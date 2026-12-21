#include "TiaAudio.h"

#include <algorithm>
#include <cmath>

namespace emu::systems::atari2600 {

namespace {

// Maximal-length shift registers, shifted right with the feedback entering at the top.
std::uint8_t stepPoly4(std::uint8_t p) // x^4 + x^3 + 1, period 15
{
    const auto feedback = static_cast<std::uint8_t>((p ^ (p >> 1)) & 1);
    return static_cast<std::uint8_t>((p >> 1) | (feedback << 3));
}
std::uint8_t stepPoly5(std::uint8_t p) // x^5 + x^3 + 1, period 31
{
    const auto feedback = static_cast<std::uint8_t>((p ^ (p >> 2)) & 1);
    return static_cast<std::uint8_t>((p >> 1) | (feedback << 4));
}
std::uint16_t stepPoly9(std::uint16_t p) // x^9 + x^5 + 1, period 511
{
    const auto feedback = static_cast<std::uint16_t>((p ^ (p >> 4)) & 1);
    return static_cast<std::uint16_t>((p >> 1) | (feedback << 8));
}

bool constantOutput(std::uint8_t audc) { return audc == 0x00 || audc == 0x0B; }

constexpr float kLevelScale = 1000.0f; // per volume step; two channels at 15 = 30000

} // namespace

void TiaAudio::reset()
{
    ch_ = {};
    clockCounter_ = 0;
    phase_ = 0;
    sum_ = 0;
    clocksInSample_ = 0;
    highPassIn_ = highPassOut_ = 0.0f;
}

void TiaAudio::write(std::uint8_t address, std::uint8_t value)
{
    switch (address & 0x3F) {
    case 0x15: ch_[0].audc = value & 0x0F; break;
    case 0x16: ch_[1].audc = value & 0x0F; break;
    case 0x17: ch_[0].audf = value & 0x1F; break;
    case 0x18: ch_[1].audf = value & 0x1F; break;
    case 0x19: ch_[0].audv = value & 0x0F; break;
    case 0x1A: ch_[1].audv = value & 0x0F; break;
    default: break;
    }
}

int TiaAudio::level(int channel) const
{
    const Channel& c = ch_[static_cast<std::size_t>(channel)];
    return (constantOutput(c.audc) || c.output) ? c.audv : 0;
}

void TiaAudio::clockChannel(Channel& c)
{
    // Frequency divider: one step every AUDF+1 audio clocks.
    if (c.divider < c.audf) {
        ++c.divider;
        return;
    }
    c.divider = 0;
    const std::uint8_t audc = c.audc;
    if ((audc & 0x0C) == 0x0C) { // AUDC C-F: extra divide by 3
        if (++c.prescaler < 3)
            return;
        c.prescaler = 0;
    }

    // The 5-bit poly and the div-31 pattern run on every divided clock and gate the output stage.
    c.poly5 = stepPoly5(c.poly5);
    c.div31 = static_cast<std::uint8_t>(c.div31 == 30 ? 0 : c.div31 + 1);
    if (constantOutput(audc))
        return;
    bool gate = true;
    if (audc & 0x02)
        gate = (audc & 0x01) ? (c.poly5 & 1) != 0 : (c.div31 == 0 || c.div31 == 13); // 13 / 18 split
    if (!gate)
        return;

    if ((audc & 0x04) || audc == 0x0A) { // pure tone (in mode A the 5-bit counter itself is the div 31)
        c.output = !c.output;
    } else if (audc == 0x08) {
        c.poly9 = stepPoly9(c.poly9);
        c.output = c.poly9 & 1;
    } else if (audc & 0x08) {
        c.output = c.poly5 & 1;
    } else {
        c.poly4 = stepPoly4(c.poly4);
        c.output = c.poly4 & 1;
    }
}

void TiaAudio::run(std::uint32_t colourClocks, AudioBuffer& out)
{
    const auto rate = static_cast<std::uint32_t>(config_.sampleRate);
    const std::uint32_t clockRate = config_.colourClock;
    while (colourClocks > 0) {
        // The level only changes on audio clocks, so advance in chunks up to the next event.
        const auto toAudioClock = static_cast<std::uint32_t>(kClocksPerAudioClock - clockCounter_);
        const std::uint32_t toSample = (clockRate - phase_ + rate - 1) / rate;
        const std::uint32_t chunk = std::min({colourClocks, toAudioClock, std::max(toSample, 1u)});

        sum_ += static_cast<std::uint64_t>(level(0) + level(1)) * chunk;
        clocksInSample_ += chunk;
        colourClocks -= chunk;
        phase_ += chunk * rate;
        clockCounter_ += static_cast<int>(chunk);

        if (clockCounter_ >= kClocksPerAudioClock) {
            clockCounter_ = 0;
            clockChannel(ch_[0]);
            clockChannel(ch_[1]);
        }
        if (phase_ >= clockRate) {
            phase_ -= clockRate;
            const float average = static_cast<float>(sum_) / static_cast<float>(std::max(clocksInSample_, 1u));
            sum_ = 0;
            clocksInSample_ = 0;
            // First-order high-pass at ~37 Hz removes the DC offset of the unipolar output.
            constexpr float kAlpha = 0.9952f;
            const float in = average * kLevelScale;
            highPassOut_ = kAlpha * (highPassOut_ + in - highPassIn_);
            highPassIn_ = in;
            out.push(static_cast<std::int16_t>(std::lround(std::clamp(highPassOut_, -32768.0f, 32767.0f))));
        }
    }
}

} // namespace emu::systems::atari2600
