#pragma once

#include "emu/Video.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace emu {

// 64-bit FNV-1a. Used for regression hashes of frames and audio, not for security.
std::uint64_t fnv1a64(std::span<const std::uint8_t> data, std::uint64_t seed = 0xcbf29ce484222325ull);

// Hash of the visible pixels of a frame (ignores row padding).
std::uint64_t hashFrame(const FrameView& frame);

// UTF-8 string <-> filesystem path (std::filesystem uses wide strings on Windows).
std::filesystem::path pathFromUtf8(std::string_view utf8);
std::string pathToUtf8(const std::filesystem::path& path);

// Lower-case extension including the dot, e.g. ".nes". Empty if none.
std::string lowerExtension(const std::filesystem::path& path);

std::optional<std::vector<std::uint8_t>> readFile(const std::filesystem::path& path);
bool writeFile(const std::filesystem::path& path, std::span<const std::uint8_t> data);

// Writes a binary PPM (P6) image of the frame.
bool writePpm(const std::filesystem::path& path, const FrameView& frame);

// Encodes the frame as a PNG image (RGB, 8 bits per channel). Self-contained: uses a small
// deflate encoder (LZ77 + fixed Huffman codes), which suits emulator screenshots well.
std::vector<std::uint8_t> encodePng(const FrameView& frame);
bool writePng(const std::filesystem::path& path, const FrameView& frame);

// CRC-32 (as used by PNG and zlib's gzip format) and Adler-32 (zlib stream checksum).
std::uint32_t crc32(std::span<const std::uint8_t> data, std::uint32_t crc = 0);
std::uint32_t adler32(std::span<const std::uint8_t> data, std::uint32_t adler = 1);

} // namespace emu
