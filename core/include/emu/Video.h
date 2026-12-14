#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace emu {

// Pixels are 32-bit 0xAARRGGBB values (SDL_PIXELFORMAT_ARGB8888). One format for every system
// keeps the frontend trivial; systems convert from their native palettes when drawing.
using Pixel = std::uint32_t;

constexpr Pixel rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    return 0xFF000000u | (Pixel(r) << 16) | (Pixel(g) << 8) | Pixel(b);
}

struct VideoSpec {
    int width = 0;            // maximum framebuffer width in pixels
    int height = 0;           // maximum framebuffer height in pixels
    double fps = 60.0;        // native refresh rate, e.g. 60.0988 for NTSC NES
    double pixelAspect = 1.0; // width/height of one pixel, e.g. 8/7 for NES
};

// Read-only view of the most recent frame. Valid until the next runFrame().
struct FrameView {
    const Pixel* pixels = nullptr;
    int width = 0;
    int height = 0;
    int pitch = 0; // distance between rows, in pixels

    const Pixel* row(int y) const { return pixels + static_cast<std::ptrdiff_t>(y) * pitch; }
};

// Convenience framebuffer that systems can render into.
class FrameBuffer {
public:
    FrameBuffer() = default;
    FrameBuffer(int width, int height) { resize(width, height); }

    void resize(int width, int height)
    {
        width_ = width;
        height_ = height;
        pixels_.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0xFF000000u);
    }

    int width() const { return width_; }
    int height() const { return height_; }

    Pixel* row(int y) { return pixels_.data() + static_cast<std::ptrdiff_t>(y) * width_; }
    void set(int x, int y, Pixel p) { row(y)[x] = p; }
    void fill(Pixel p) { std::fill(pixels_.begin(), pixels_.end(), p); }

    std::vector<Pixel>& pixels() { return pixels_; }
    const std::vector<Pixel>& pixels() const { return pixels_; }

    FrameView view() const { return {pixels_.data(), width_, height_, width_}; }

private:
    std::vector<Pixel> pixels_;
    int width_ = 0;
    int height_ = 0;
};

} // namespace emu
