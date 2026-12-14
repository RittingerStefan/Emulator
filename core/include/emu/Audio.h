#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu {

// Audio is signed 16-bit, interleaved when channels == 2.
struct AudioSpec {
    int sampleRate = 48000; // the system's output rate; the frontend resamples to the device
    int channels = 1;
};

// Accumulates samples produced during a frame until the frontend drains them.
class AudioBuffer {
public:
    void push(std::int16_t sample) { samples_.push_back(sample); }
    void push(std::int16_t left, std::int16_t right)
    {
        samples_.push_back(left);
        samples_.push_back(right);
    }

    // Copies up to out.size() samples, removes them from the buffer and returns the count.
    std::size_t read(std::span<std::int16_t> out)
    {
        const std::size_t n = std::min(out.size(), samples_.size());
        std::copy_n(samples_.begin(), n, out.begin());
        samples_.erase(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(n));
        return n;
    }

    std::size_t size() const { return samples_.size(); }
    void clear() { samples_.clear(); }

private:
    std::vector<std::int16_t> samples_;
};

} // namespace emu
