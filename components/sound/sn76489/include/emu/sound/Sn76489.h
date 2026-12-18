#pragma once

// Texas Instruments SN76489 programmable sound generator, in the variant built into Sega's
// VDPs (Master System, Game Gear, Mega Drive): three square-wave tone channels and one noise
// channel, each with a 4-bit attenuator in 2 dB steps.
//
// Sega's version differs from TI's in the noise generator (16-bit LFSR tapped at bits 0 and
// 3) and in tone period 0, which outputs a constant level instead of the lowest pitch (used for
// sample playback). The Game Gear adds a register that routes each channel to the left and/or
// right speaker.
//
// The chip is clocked from the CPU clock divided by 16. run() advances it by CPU cycles and
// produces output samples at `sampleRate` (box-filter downsampling followed by a DC blocker,
// like the coupling capacitor in the console).

#include "emu/Audio.h"

#include <array>
#include <cstdint>

namespace emu::sound {

class Sn76489 {
public:
    struct Config {
        std::uint32_t cpuClock = 3579545; // Hz; the PSG ticks once every 16 CPU cycles
        int sampleRate = 48000;
        bool stereo = false;               // produce interleaved L/R samples (Game Gear)
    };

    Sn76489() = default;
    explicit Sn76489(const Config& config) : config_(config) {}

    void setConfig(const Config& config) { config_ = config; }
    const Config& config() const { return config_; }

    // Power-on state: all channels silent, noise register cleared.
    void reset();

    // A byte written to the chip's data port.
    void write(std::uint8_t value);

    // Game Gear port $06: bits 7-4 enable channels 3-0 on the left, bits 3-0 on the right.
    void writeStereo(std::uint8_t value) { stereo_ = value; }

    // Advances the chip by `cpuCycles` CPU cycles, appending samples to `out`.
    void run(std::uint64_t cpuCycles, AudioBuffer& out);

    // --- inspection (debugger, tests) ---------------------------------------------------
    std::uint16_t tonePeriod(int channel) const { return tone_[static_cast<std::size_t>(channel)].period; }
    std::uint8_t attenuation(int channel) const { return volume_[static_cast<std::size_t>(channel)]; }
    std::uint8_t noiseControl() const { return noise_.control; }
    std::uint16_t lfsr() const { return noise_.lfsr; }
    std::uint8_t stereo() const { return stereo_; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("sn76489");
        for (auto& t : self.tone_) {
            ar.io(t.period);
            ar.io(t.counter);
            ar.io(t.high);
        }
        ar.io(self.noise_.control);
        ar.io(self.noise_.counter);
        ar.io(self.noise_.flipFlop);
        ar.io(self.noise_.lfsr);
        ar.io(self.volume_);
        ar.io(self.latch_);
        ar.io(self.stereo_);
        ar.io(self.cycleRemainder_);
        ar.io(self.phase_);
        ar.io(self.ticksInSample_);
        ar.io(self.sumLeft_);
        ar.io(self.sumRight_);
        ar.io(self.highPassInL_);
        ar.io(self.highPassOutL_);
        ar.io(self.highPassInR_);
        ar.io(self.highPassOutR_);
    }

private:
    struct Tone {
        std::uint16_t period = 0; // 10 bits
        std::uint16_t counter = 0;
        bool high = true;
    };
    struct Noise {
        std::uint8_t control = 0; // bit 2: white noise; bits 1-0: rate (3 = tone 2's period)
        std::uint16_t counter = 0;
        bool flipFlop = false;
        std::uint16_t lfsr = 0x8000;
    };

    void tick(); // one PSG clock (16 CPU cycles)
    void emitSample(AudioBuffer& out);

    Config config_;
    std::array<Tone, 3> tone_{};
    Noise noise_;
    std::array<std::uint8_t, 4> volume_{0x0F, 0x0F, 0x0F, 0x0F}; // attenuation, 15 = off
    std::uint8_t latch_ = 0;    // channel * 2 + (1 = volume) selected by the last latch byte
    std::uint8_t stereo_ = 0xFF;

    // resampling
    std::uint8_t cycleRemainder_ = 0; // CPU cycles not yet worth a PSG tick
    std::uint32_t phase_ = 0;
    std::uint32_t ticksInSample_ = 0;
    std::int32_t sumLeft_ = 0;
    std::int32_t sumRight_ = 0;
    float highPassInL_ = 0, highPassOutL_ = 0;
    float highPassInR_ = 0, highPassOutR_ = 0;
};

} // namespace emu::sound
