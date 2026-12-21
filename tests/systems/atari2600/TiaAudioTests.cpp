// TIA audio: waveform periods for each AUDC mode, the AUDF divider, output rate and pitch.

#include "TiaAudio.h"
#include "emu/State.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <vector>

using emu::systems::atari2600::TiaAudio;

namespace {

constexpr std::uint8_t AUDC0 = 0x15, AUDF0 = 0x17, AUDV0 = 0x19, AUDC1 = 0x16, AUDV1 = 0x1A;

// Channel 0's level after each of `n` audio clocks.
std::vector<int> levels(TiaAudio& audio, int n)
{
    emu::AudioBuffer sink;
    std::vector<int> v;
    for (int i = 0; i < n; ++i) {
        audio.run(TiaAudio::kClocksPerAudioClock, sink);
        v.push_back(audio.level(0));
    }
    return v;
}

// Smallest period of the sequence's tail (ignoring the first `skip` values).
int period(const std::vector<int>& v, int skip)
{
    const int n = static_cast<int>(v.size());
    for (int p = 1; p < (n - skip) / 2; ++p) {
        bool ok = true;
        for (int i = skip; i + p < n && ok; ++i)
            ok = v[static_cast<std::size_t>(i)] == v[static_cast<std::size_t>(i + p)];
        if (ok)
            return p;
    }
    return -1;
}

TiaAudio channel0(std::uint8_t audc, std::uint8_t audf)
{
    TiaAudio audio;
    audio.write(AUDC0, audc);
    audio.write(AUDF0, audf);
    audio.write(AUDV0, 15);
    return audio;
}

} // namespace

TEST_CASE("TIA audio: waveform periods per AUDC", "[tia-audio]")
{
    struct Mode {
        std::uint8_t audc;
        int period; // in divided clocks
    };
    const auto mode = GENERATE(Mode{0x1, 15}, Mode{0x4, 2}, Mode{0x5, 2}, Mode{0x6, 31}, Mode{0x8, 511},
                               Mode{0x9, 31}, Mode{0xA, 31}, Mode{0xC, 6}, Mode{0xD, 6}, Mode{0xE, 93},
                               Mode{0x3, 465}, Mode{0x7, 31}, Mode{0xF, 93}, Mode{0x2, 465});
    CAPTURE(mode.audc);
    auto audio = channel0(mode.audc, 0);
    const auto v = levels(audio, 4000);
    CHECK(period(v, 1000) == mode.period);
}

TEST_CASE("TIA audio: AUDF divides the clock", "[tia-audio]")
{
    const auto audf = GENERATE(std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{7}, std::uint8_t{31});
    auto audio = channel0(0x4, audf);
    const auto v = levels(audio, 1000);
    CHECK(period(v, 100) == 2 * (audf + 1));
}

TEST_CASE("TIA audio: div 31 is 13 high, 18 low", "[tia-audio]")
{
    auto audio = channel0(0x6, 0);
    const auto v = levels(audio, 31 * 4);
    int high = 0;
    for (std::size_t i = 31; i < 62; ++i)
        high += v[i] != 0;
    CHECK((high == 13 || high == 18));
}

TEST_CASE("TIA audio: AUDC 0 outputs the volume directly", "[tia-audio]")
{
    TiaAudio audio;
    audio.write(AUDC0, 0);
    audio.write(AUDV0, 9);
    CHECK(audio.level(0) == 9);
    audio.write(AUDV0, 3);
    CHECK(audio.level(0) == 3);
    audio.write(AUDC1, 0x0B);
    audio.write(AUDV1, 15);
    CHECK(audio.level(1) == 15);
}

TEST_CASE("TIA audio: output rate and pitch", "[tia-audio]")
{
    // AUDC 4, AUDF 31: 31399.5 / 64 = 490.6 Hz.
    auto audio = channel0(0x4, 31);
    emu::AudioBuffer out;
    audio.run(3579545, out); // one second
    std::vector<std::int16_t> s(out.size());
    out.read(s);
    CHECK(s.size() >= 47999);
    CHECK(s.size() <= 48001);

    int crossings = 0;
    for (std::size_t i = 4800; i + 1 < s.size(); ++i) // skip the high-pass settling
        crossings += (s[i] < 0) != (s[i + 1] < 0);
    const double hz = crossings / 2.0 / ((static_cast<double>(s.size()) - 4800) / 48000.0);
    CHECK(hz > 485.0);
    CHECK(hz < 496.0);

    // Silence (volume 0) gives a flat zero output.
    TiaAudio quiet;
    emu::AudioBuffer q;
    quiet.run(100000, q);
    std::vector<std::int16_t> z(q.size());
    q.read(z);
    for (const auto x : z)
        REQUIRE(x == 0);
}

TEST_CASE("TIA audio: state round trip", "[tia-audio]")
{
    auto a = channel0(0x8, 3);
    emu::AudioBuffer sink;
    a.run(12345, sink);

    emu::StateWriter w;
    TiaAudio::serialize(a, w);
    TiaAudio b;
    emu::StateReader r(w.data());
    TiaAudio::serialize(b, r);

    emu::AudioBuffer oa, ob;
    a.run(200000, oa);
    b.run(200000, ob);
    std::vector<std::int16_t> sa(oa.size()), sb(ob.size());
    oa.read(sa);
    ob.read(sb);
    CHECK(sa == sb);
}
