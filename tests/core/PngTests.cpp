#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace {

std::uint32_t be32(const std::vector<std::uint8_t>& d, std::size_t at)
{
    return (std::uint32_t{d.at(at)} << 24) | (std::uint32_t{d.at(at + 1)} << 16) | (std::uint32_t{d.at(at + 2)} << 8) |
           d.at(at + 3);
}

// Minimal inflate for what encodePng produces (fixed Huffman blocks; stored blocks too).
class Inflater {
public:
    explicit Inflater(const std::vector<std::uint8_t>& in) : in_(in) {}

    std::vector<std::uint8_t> run()
    {
        std::vector<std::uint8_t> out;
        bool last = false;
        while (!last) {
            last = bits(1);
            const auto type = bits(2);
            if (type == 0) {
                bit_ = 0;
                ++pos_;
                const std::size_t len = in_.at(pos_) | (in_.at(pos_ + 1) << 8);
                pos_ += 4;
                for (std::size_t i = 0; i < len; ++i)
                    out.push_back(in_.at(pos_++));
                continue;
            }
            if (type != 1)
                throw std::runtime_error("unsupported block type");
            for (;;) {
                const int sym = literal();
                if (sym < 256) {
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    static const int lbase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
                    static const int lextra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
                    static const int dbase[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
                    static const int dextra[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
                    const int l = sym - 257;
                    const int length = lbase[l] + static_cast<int>(bits(lextra[l]));
                    int d = 0;
                    for (int i = 0; i < 5; ++i)
                        d = (d << 1) | static_cast<int>(bits(1));
                    const int distance = dbase[d] + static_cast<int>(bits(dextra[d]));
                    if (distance > static_cast<int>(out.size()))
                        throw std::runtime_error("distance too far back");
                    for (int i = 0; i < length; ++i)
                        out.push_back(out[out.size() - static_cast<std::size_t>(distance)]);
                }
            }
        }
        if (bit_)
            ++pos_;
        adlerAt = pos_;
        return out;
    }

    std::size_t adlerAt = 0;

private:
    std::uint32_t bits(int n)
    {
        std::uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            v |= ((in_.at(pos_) >> bit_) & 1u) << i;
            if (++bit_ == 8) {
                bit_ = 0;
                ++pos_;
            }
        }
        return v;
    }

    int literal()
    {
        int code = 0;
        for (int len = 1; len <= 9; ++len) {
            code = (code << 1) | static_cast<int>(bits(1));
            if (len == 7 && code <= 23)
                return 256 + code;
            if (len == 8 && code >= 48 && code <= 191)
                return code - 48;
            if (len == 8 && code >= 192 && code <= 199)
                return 280 + code - 192;
            if (len == 9 && code >= 400)
                return 144 + code - 400;
        }
        throw std::runtime_error("bad literal code");
    }

    const std::vector<std::uint8_t>& in_;
    std::size_t pos_ = 0;
    int bit_ = 0;
};

} // namespace

TEST_CASE("checksums match their reference values")
{
    const std::string text = "123456789";
    const std::span<const std::uint8_t> data(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    CHECK(emu::crc32(data) == 0xCBF43926u);
    CHECK(emu::adler32(data) == 0x091E01DEu);
}

TEST_CASE("PNG screenshots decode back to the original pixels")
{
    emu::FrameBuffer frame(97, 61);
    for (int y = 0; y < frame.height(); ++y)
        for (int x = 0; x < frame.width(); ++x) {
            // Flat areas (compressible) plus some noise (literals).
            const auto noise = static_cast<std::uint8_t>((x * 131 + y * 71) ^ (x * y));
            frame.set(x, y, x < 40 ? emu::rgb(0x20, 0x40, 0x80) : emu::rgb(noise, static_cast<std::uint8_t>(y * 4), 0x7F));
        }

    const auto png = emu::encodePng(frame.view());
    REQUIRE(png.size() > 8);
    const std::vector<std::uint8_t> signature = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    REQUIRE(std::vector<std::uint8_t>(png.begin(), png.begin() + 8) == signature);

    // Walk the chunks, checking each CRC, and collect IHDR / IDAT.
    std::size_t at = 8;
    std::vector<std::uint8_t> idat;
    bool sawEnd = false;
    while (at < png.size()) {
        const std::uint32_t len = be32(png, at);
        const std::string type(png.begin() + static_cast<std::ptrdiff_t>(at + 4), png.begin() + static_cast<std::ptrdiff_t>(at + 8));
        const std::span<const std::uint8_t> body(png.data() + at + 4, len + 4);
        CHECK(be32(png, at + 8 + len) == emu::crc32(body));
        if (type == "IHDR") {
            CHECK(be32(png, at + 8) == 97);
            CHECK(be32(png, at + 12) == 61);
            CHECK(png[at + 16] == 8);
            CHECK(png[at + 17] == 2);
        } else if (type == "IDAT") {
            idat.insert(idat.end(), png.begin() + static_cast<std::ptrdiff_t>(at + 8),
                        png.begin() + static_cast<std::ptrdiff_t>(at + 8 + len));
        } else if (type == "IEND") {
            sawEnd = true;
        }
        at += 12 + len;
    }
    CHECK(sawEnd);

    REQUIRE(idat.size() > 6);
    CHECK(((idat[0] << 8) | idat[1]) % 31 == 0); // zlib header check
    const std::vector<std::uint8_t> deflated(idat.begin() + 2, idat.end());
    Inflater inflater(deflated);
    const auto raw = inflater.run();
    REQUIRE(raw.size() == static_cast<std::size_t>(61 * (1 + 97 * 3)));
    CHECK(be32(deflated, inflater.adlerAt) == emu::adler32(raw));

    for (int y = 0; y < 61; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * (1 + 97 * 3);
        REQUIRE(raw[row] == 0);
        for (int x = 0; x < 97; ++x) {
            const emu::Pixel p = frame.row(y)[x];
            const std::size_t i = row + 1 + static_cast<std::size_t>(x) * 3;
            REQUIRE(raw[i] == static_cast<std::uint8_t>(p >> 16));
            REQUIRE(raw[i + 1] == static_cast<std::uint8_t>(p >> 8));
            REQUIRE(raw[i + 2] == static_cast<std::uint8_t>(p));
        }
    }
    // Compression actually happens (half of the image is noise, the other half flat).
    CHECK(png.size() < raw.size());
}
