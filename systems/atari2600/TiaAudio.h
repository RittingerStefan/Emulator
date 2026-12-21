#pragma once

// The TIA's two sound channels. Each channel has a 5-bit frequency divider (AUDF), a 4-bit
// volume (AUDV) and a 4-bit control register (AUDC) that picks the waveform:
//
//   AUDC  waveform                         AUDC  waveform
//   0, B  constant (volume = output level) 8     9-bit poly (white noise)
//   1     4-bit poly                       9     5-bit poly
//   2     div 31 gated -> 4-bit poly       6, A  div 31 (pure tone)
//   3     5-bit poly gated -> 4-bit poly   C, D  div 6 (div 2 after a div 3 prescaler)
//   4, 5  div 2 (pure tone)                E     div 93 (div 31 after a div 3 prescaler)
//   7     5-bit poly gated -> div 2        F     5-bit poly gated -> div 2, div 3 prescaler
//
// The channels are clocked twice per scan line (every 114 colour clocks, ~31.4 kHz on NTSC);
// a channel's waveform advances once every AUDF+1 such clocks. The structure follows the
// behavioural description in the Stella Programmer's Guide and Ron Fries' TIASound notes:
// the 5-bit poly (or the div-31 pattern) gates the clock of the output stage, which is then a
// toggle (pure tones), the 4-bit poly or the 5/9-bit poly.
//
// run() turns the channel levels into 16-bit samples at `sampleRate`, averaging over each
// sample period (a box filter) and removing the DC offset, as the console's output stage does.

#include "emu/Audio.h"

#include <array>
#include <cstdint>

namespace emu::systems::atari2600 {

class TiaAudio {
public:
    struct Config {
        std::uint32_t colourClock = 3579545; // Hz (PAL: 3546894)
        int sampleRate = 48000;
    };
    static constexpr int kClocksPerAudioClock = 114;

    TiaAudio() { reset(); }
    void setConfig(const Config& config) { config_ = config; }
    void reset();

    // AUDC0 ($15) ... AUDV1 ($1A); other addresses are ignored.
    void write(std::uint8_t address, std::uint8_t value);
    // Advances by `colourClocks`, appending samples to `out`.
    void run(std::uint32_t colourClocks, AudioBuffer& out);

    // Current output level of a channel (0-15), for tests and the debugger.
    int level(int channel) const;
    std::uint8_t audc(int channel) const { return ch_[static_cast<std::size_t>(channel)].audc; }
    std::uint8_t audf(int channel) const { return ch_[static_cast<std::size_t>(channel)].audf; }
    std::uint8_t audv(int channel) const { return ch_[static_cast<std::size_t>(channel)].audv; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("tia-audio");
        for (auto& c : self.ch_) {
            ar.io(c.audc);
            ar.io(c.audf);
            ar.io(c.audv);
            ar.io(c.divider);
            ar.io(c.prescaler);
            ar.io(c.poly4);
            ar.io(c.poly5);
            ar.io(c.poly9);
            ar.io(c.div31);
            ar.io(c.output);
        }
        ar.io(self.clockCounter_);
        ar.io(self.phase_);
        ar.io(self.sum_);
        ar.io(self.clocksInSample_);
        ar.io(self.highPassIn_);
        ar.io(self.highPassOut_);
    }

private:
    struct Channel {
        std::uint8_t audc = 0, audf = 0, audv = 0;
        std::uint8_t divider = 0;   // counts audio clocks up to AUDF
        std::uint8_t prescaler = 0; // div 3 for AUDC C-F
        std::uint8_t poly4 = 0x0F;
        std::uint8_t poly5 = 0x1F;
        std::uint16_t poly9 = 0x1FF;
        std::uint8_t div31 = 0;     // position in the 31-step pattern
        bool output = false;
    };
    static void clockChannel(Channel& c);

    Config config_{};
    std::array<Channel, 2> ch_{};
    int clockCounter_ = 0;      // colour clocks since the last audio clock
    std::uint32_t phase_ = 0;   // output sample phase (in units of sampleRate / colourClock)
    std::uint64_t sum_ = 0;     // summed level over the current sample
    std::uint32_t clocksInSample_ = 0;
    float highPassIn_ = 0.0f, highPassOut_ = 0.0f;
};

} // namespace emu::systems::atari2600
