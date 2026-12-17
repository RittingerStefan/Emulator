#include "emu/Util.h"

#include <algorithm>
#include <array>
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

// --- PNG ------------------------------------------------------------------------------

namespace emu {

std::uint32_t crc32(std::span<const std::uint8_t> data, std::uint32_t crc)
{
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (std::uint8_t b : data)
        crc = table[(crc ^ b) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

std::uint32_t adler32(std::span<const std::uint8_t> data, std::uint32_t adler)
{
    std::uint32_t a = adler & 0xFFFF, b = adler >> 16;
    for (std::uint8_t byte : data) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

namespace {

// Writes bits least-significant first, as deflate requires.
class BitWriter {
public:
    explicit BitWriter(std::vector<std::uint8_t>& out) : out_(out) {}

    void bits(std::uint32_t value, int count)
    {
        for (int i = 0; i < count; ++i) {
            acc_ |= ((value >> i) & 1u) << used_;
            if (++used_ == 8)
                flushByte();
        }
    }

    // Huffman codes are defined most-significant bit first.
    void code(std::uint32_t value, int count)
    {
        for (int i = count - 1; i >= 0; --i)
            bits((value >> i) & 1u, 1);
    }

    void finish()
    {
        if (used_)
            flushByte();
    }

private:
    void flushByte()
    {
        out_.push_back(static_cast<std::uint8_t>(acc_));
        acc_ = 0;
        used_ = 0;
    }

    std::vector<std::uint8_t>& out_;
    std::uint32_t acc_ = 0;
    int used_ = 0;
};

constexpr std::array<std::uint16_t, 29> kLengthBase = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtra = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<std::uint16_t, 30> kDistBase = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                                     33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<std::uint8_t, 30> kDistExtra = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                     6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void putSymbol(BitWriter& w, int symbol)
{
    if (symbol < 144)
        w.code(static_cast<std::uint32_t>(0x30 + symbol), 8);
    else if (symbol < 256)
        w.code(static_cast<std::uint32_t>(0x190 + symbol - 144), 9);
    else if (symbol < 280)
        w.code(static_cast<std::uint32_t>(symbol - 256), 7);
    else
        w.code(static_cast<std::uint32_t>(0xC0 + symbol - 280), 8);
}

void putMatch(BitWriter& w, int length, int distance)
{
    int l = 28;
    while (kLengthBase[static_cast<std::size_t>(l)] > length)
        --l;
    putSymbol(w, 257 + l);
    w.bits(static_cast<std::uint32_t>(length - kLengthBase[static_cast<std::size_t>(l)]),
           kLengthExtra[static_cast<std::size_t>(l)]);
    int d = 29;
    while (kDistBase[static_cast<std::size_t>(d)] > distance)
        --d;
    w.code(static_cast<std::uint32_t>(d), 5);
    w.bits(static_cast<std::uint32_t>(distance - kDistBase[static_cast<std::size_t>(d)]),
           kDistExtra[static_cast<std::size_t>(d)]);
}

// zlib stream: one fixed-Huffman deflate block, greedy LZ77 with hash chains.
std::vector<std::uint8_t> zlibCompress(std::span<const std::uint8_t> in)
{
    constexpr int kWindow = 32768, kMaxLen = 258, kMinLen = 3, kMaxChain = 64;
    constexpr int kHashBits = 15;
    std::vector<std::uint8_t> out = {0x78, 0x01};
    BitWriter w(out);
    w.bits(1, 1); // final block
    w.bits(1, 2); // fixed Huffman codes

    const int n = static_cast<int>(in.size());
    std::vector<int> head(1 << kHashBits, -1), prev(static_cast<std::size_t>(n), -1);
    const auto hash = [&](int i) {
        return static_cast<int>(((in[static_cast<std::size_t>(i)] << 10) ^ (in[static_cast<std::size_t>(i) + 1] << 5) ^
                                 in[static_cast<std::size_t>(i) + 2]) &
                                ((1 << kHashBits) - 1));
    };
    const auto insert = [&](int i) {
        if (i + 2 < n) {
            const int h = hash(i);
            prev[static_cast<std::size_t>(i)] = head[static_cast<std::size_t>(h)];
            head[static_cast<std::size_t>(h)] = i;
        }
    };

    int i = 0;
    while (i < n) {
        int bestLen = 0, bestDist = 0;
        if (i + kMinLen <= n) {
            int candidate = head[static_cast<std::size_t>(hash(i))];
            for (int chain = 0; candidate >= 0 && i - candidate <= kWindow && chain < kMaxChain; ++chain) {
                int len = 0;
                const int limit = std::min(kMaxLen, n - i);
                while (len < limit && in[static_cast<std::size_t>(candidate + len)] == in[static_cast<std::size_t>(i + len)])
                    ++len;
                if (len > bestLen) {
                    bestLen = len;
                    bestDist = i - candidate;
                    if (len == limit)
                        break;
                }
                candidate = prev[static_cast<std::size_t>(candidate)];
            }
        }
        if (bestLen >= kMinLen) {
            putMatch(w, bestLen, bestDist);
            for (int k = 0; k < bestLen; ++k)
                insert(i + k);
            i += bestLen;
        } else {
            putSymbol(w, in[static_cast<std::size_t>(i)]);
            insert(i);
            ++i;
        }
    }
    putSymbol(w, 256); // end of block
    w.finish();

    const std::uint32_t adler = adler32(in);
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<std::uint8_t>(adler >> shift));
    return out;
}

void putBigEndian(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<std::uint8_t>(value >> shift));
}

void putChunk(std::vector<std::uint8_t>& png, const char* type, std::span<const std::uint8_t> data)
{
    putBigEndian(png, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    putBigEndian(png, crc32({png.data() + start, png.size() - start}));
}

} // namespace

std::vector<std::uint8_t> encodePng(const FrameView& frame)
{
    // Raw image data: each row is a filter-type byte (0 = none) followed by RGB triples.
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(frame.height) * (1 + static_cast<std::size_t>(frame.width) * 3));
    for (int y = 0; y < frame.height; ++y) {
        raw.push_back(0);
        const Pixel* row = frame.row(y);
        for (int x = 0; x < frame.width; ++x) {
            raw.push_back(static_cast<std::uint8_t>(row[x] >> 16));
            raw.push_back(static_cast<std::uint8_t>(row[x] >> 8));
            raw.push_back(static_cast<std::uint8_t>(row[x]));
        }
    }

    std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> ihdr;
    putBigEndian(ihdr, static_cast<std::uint32_t>(frame.width));
    putBigEndian(ihdr, static_cast<std::uint32_t>(frame.height));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0}); // 8-bit, truecolour, deflate, no filter, no interlace
    putChunk(png, "IHDR", ihdr);
    putChunk(png, "IDAT", zlibCompress(raw));
    putChunk(png, "IEND", {});
    return png;
}

bool writePng(const std::filesystem::path& path, const FrameView& frame)
{
    return writeFile(path, encodePng(frame));
}

} // namespace emu
