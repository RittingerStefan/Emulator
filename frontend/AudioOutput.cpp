#include "AudioOutput.h"

#include <algorithm>

namespace frontend {

namespace {

constexpr double kTargetMs = 60.0;   // desired queue length
constexpr double kMaxMs = 250.0;     // beyond this we are hopelessly behind: drop the queue
constexpr double kMaxAdjust = 0.005; // ±0.5% playback-rate correction

} // namespace

bool AudioOutput::open(const emu::AudioSpec& spec)
{
    close();
    spec_ = spec;
    const SDL_AudioSpec src{SDL_AUDIO_S16, spec.channels, spec.sampleRate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &src, nullptr, nullptr);
    if (!stream_) {
        SDL_Log("audio disabled: %s", SDL_GetError());
        return false;
    }
    ratio_ = 1.0;
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

void AudioOutput::close()
{
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
}

double AudioOutput::queuedMs() const
{
    if (!stream_)
        return 0.0;
    const int bytes = SDL_GetAudioStreamQueued(stream_);
    const double bytesPerMs = spec_.sampleRate * spec_.channels * 2 / 1000.0;
    return bytes / bytesPerMs;
}

void AudioOutput::push(std::span<const std::int16_t> samples)
{
    if (!stream_ || samples.empty())
        return;

    const double queued = queuedMs();
    if (queued > kMaxMs)
        SDL_ClearAudioStream(stream_);

    // Proportional controller: a full queue plays slightly faster, an empty one slightly slower.
    const double error = (queued - kTargetMs) / kTargetMs;
    ratio_ = 1.0 + std::clamp(error, -1.0, 1.0) * kMaxAdjust;
    SDL_SetAudioStreamFrequencyRatio(stream_, static_cast<float>(ratio_));

    SDL_PutAudioStreamData(stream_, samples.data(), static_cast<int>(samples.size_bytes()));
}

void AudioOutput::setPaused(bool paused)
{
    if (!stream_)
        return;
    if (paused)
        SDL_PauseAudioStreamDevice(stream_);
    else
        SDL_ResumeAudioStreamDevice(stream_);
}

void AudioOutput::clear()
{
    if (stream_)
        SDL_ClearAudioStream(stream_);
}

} // namespace frontend
