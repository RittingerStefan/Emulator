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

} // namespace emu
