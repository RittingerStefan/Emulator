#pragma once

#include "emu/Audio.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <span>

namespace frontend {

// Plays the system's samples through an SDL audio stream (which also resamples to the device
// rate). Uses dynamic rate control: the playback rate is nudged by at most ±0.5% so the
// queue hovers around a target latency, absorbing the small mismatch between the emulated
// frame rate and the real one without audible pitch change, crackles or drift.
class AudioOutput {
public:
    ~AudioOutput() { close(); }

    bool open(const emu::AudioSpec& spec);
    void close();

    void push(std::span<const std::int16_t> samples);
    void setPaused(bool paused);
    void clear();

    bool isOpen() const { return stream_ != nullptr; }
    double queuedMs() const;
    double rateRatio() const { return ratio_; }

private:
    SDL_AudioStream* stream_ = nullptr;
    emu::AudioSpec spec_;
    double ratio_ = 1.0;
};

} // namespace frontend
