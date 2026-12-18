// SN76489 register interface, tone frequencies, noise generator and output format.

#include "emu/State.h"
#include "emu/sound/Sn76489.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <vector>

using emu::sound::Sn76489;

namespace {

constexpr std::uint32_t kClock = 3579545;

// Counts sign changes of a mono signal: two per period of a square wave.
int zeroCrossings(const std::vector<std::int16_t>& s)
{
    int n = 0;
    for (std::size_t i = 1; i < s.size(); ++i)
        if ((s[i - 1] < 0) != (s[i] < 0))
            ++n;
    return n;
}

std::vector<std::int16_t> drain(emu::AudioBuffer& buffer)
{
    std::vector<std::int16_t> out(buffer.size());
    buffer.read(out);
    return out;
}

} // namespace

TEST_CASE("SN76489: latch and data bytes set a 10-bit tone period", "[sn76489]")
{
    Sn76489 psg;
    psg.reset();
    psg.write(0x80 | 0x0E); // channel 0 tone, low bits $E
    psg.write(0x3F);        // high bits $3F
    CHECK(psg.tonePeriod(0) == 0x3FE);
    psg.write(0xA0 | 0x05); // channel 1 tone, low $5 (high bits stay 0)
    CHECK(psg.tonePeriod(1) == 0x005);
    psg.write(0x12); // data byte goes to the last latched register (channel 1)
    CHECK(psg.tonePeriod(1) == 0x125);
    psg.write(0x90 | 0x03); // channel 0 attenuation 3
    CHECK(psg.attenuation(0) == 3);
    psg.write(0x07); // data byte after a volume latch changes the volume
    CHECK(psg.attenuation(0) == 7);
    CHECK(psg.tonePeriod(0) == 0x3FE);
}

TEST_CASE("SN76489: writing the noise register resets the shift register", "[sn76489]")
{
    Sn76489 psg;
    psg.reset();
    psg.write(0xE0 | 0x04); // white noise, fastest rate
    emu::AudioBuffer out;
    psg.run(100000, out);
    CHECK(psg.lfsr() != 0x8000);
    psg.write(0xE0 | 0x04);
    CHECK(psg.lfsr() == 0x8000);
    CHECK(psg.noiseControl() == 0x04);
}

TEST_CASE("SN76489: tone frequency is clock / (32 * period)", "[sn76489]")
{
    Sn76489 psg({kClock, 48000, false});
    psg.reset();
    const int period = 0xFE; // 3579545 / (32 * 254) = 440.4 Hz
    psg.write(static_cast<std::uint8_t>(0x80 | (period & 0x0F)));
    psg.write(static_cast<std::uint8_t>(period >> 4));
    psg.write(0x90); // channel 0 at full volume
    emu::AudioBuffer out;
    psg.run(kClock, out); // one second
    const auto samples = drain(out);
    CHECK(std::abs(static_cast<long>(samples.size()) - 48000) <= 1);
    const double hz = zeroCrossings(samples) / 2.0;
    CHECK(std::abs(hz - 3579545.0 / (32.0 * period)) < 2.0);
}

TEST_CASE("SN76489: silent channels produce silence, stereo routes channels", "[sn76489]")
{
    Sn76489 psg({kClock, 48000, true});
    psg.reset();
    emu::AudioBuffer out;
    psg.run(kClock / 10, out);
    auto samples = drain(out);
    REQUIRE(samples.size() % 2 == 0);
    for (auto s : samples)
        CHECK(s == 0);

    psg.write(0x80 | 0x0F); // channel 0: period $00F
    psg.write(0x00);
    psg.write(0x90);
    psg.writeStereo(0x10); // channel 0 on the left only
    psg.run(kClock / 10, out);
    samples = drain(out);
    long left = 0, right = 0;
    for (std::size_t i = 0; i < samples.size(); i += 2) {
        left += std::abs(samples[i]);
        right += std::abs(samples[i + 1]);
    }
    CHECK(left > 0);
    CHECK(right == 0);
}

TEST_CASE("SN76489: state round trip", "[sn76489]")
{
    Sn76489 a;
    a.reset();
    a.write(0x85);
    a.write(0x10);
    a.write(0x91);
    a.write(0xE5);
    emu::AudioBuffer outA;
    a.run(12345, outA);

    emu::StateWriter w;
    Sn76489::serialize(a, w);
    Sn76489 b;
    emu::StateReader r(w.data());
    Sn76489::serialize(b, r);

    emu::AudioBuffer outB;
    a.run(50000, outA);
    b.run(50000, outB);
    const auto sa = drain(outA);
    const auto sb = drain(outB);
    REQUIRE(sa.size() >= sb.size());
    CHECK(std::equal(sb.begin(), sb.end(), sa.end() - static_cast<std::ptrdiff_t>(sb.size())));
}
