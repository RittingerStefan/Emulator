#include "emu/Util.h"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace emu {

std::uint64_t fnv1a64(std::span<const std::uint8_t> data, std::uint64_t seed)
{
    std::uint64_t h = seed;
    for (std::uint8_t b : data) {
        h ^= b;
        h *= 0x100000001b3ull;
    }
    return h;
}

std::uint64_t hashFrame(const FrameView& frame)
{
    std::uint64_t h = fnv1a64({});
    const std::uint32_t dims[2] = {static_cast<std::uint32_t>(frame.width), static_cast<std::uint32_t>(frame.height)};
    h = fnv1a64({reinterpret_cast<const std::uint8_t*>(dims), sizeof(dims)}, h);
    for (int y = 0; y < frame.height; ++y) {
        const auto* row = reinterpret_cast<const std::uint8_t*>(frame.row(y));
        h = fnv1a64({row, static_cast<std::size_t>(frame.width) * sizeof(Pixel)}, h);
    }
    return h;
}

std::filesystem::path pathFromUtf8(std::string_view utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string pathToUtf8(const std::filesystem::path& path)
{
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

std::string lowerExtension(const std::filesystem::path& path)
{
    std::string ext = pathToUtf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::optional<std::vector<std::uint8_t>> readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return std::nullopt;
    const std::streamsize size = in.tellg();
    if (size < 0)
        return std::nullopt;
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data.data()), size))
        return std::nullopt;
    return data;
}

bool writeFile(const std::filesystem::path& path, std::span<const std::uint8_t> data)
{
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);

    // Write to a temporary file first so a crash never leaves a truncated save behind.
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out)
            return false;
    }
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

bool writePpm(const std::filesystem::path& path, const FrameView& frame)
{
    std::vector<std::uint8_t> data;
    const std::string header = "P6\n" + std::to_string(frame.width) + " " + std::to_string(frame.height) + "\n255\n";
    data.insert(data.end(), header.begin(), header.end());
    for (int y = 0; y < frame.height; ++y) {
        const Pixel* row = frame.row(y);
        for (int x = 0; x < frame.width; ++x) {
            data.push_back(static_cast<std::uint8_t>(row[x] >> 16));
            data.push_back(static_cast<std::uint8_t>(row[x] >> 8));
            data.push_back(static_cast<std::uint8_t>(row[x]));
        }
    }
    return writeFile(path, data);
}

} // namespace emu
