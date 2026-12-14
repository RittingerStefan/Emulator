// Generic checks that every registered system must pass. They run automatically for each
// system added with emu_add_system(), so a new platform gets them for free.
//
// Systems that need a ROM are skipped until test ROMs are wired in (tests/roms/<id>/).

#include "emu/StateFile.h"
#include "emu/SystemRegistry.h"
#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

namespace {

const emu::SystemRegistry& registry()
{
    static const emu::SystemRegistry r = [] {
        emu::SystemRegistry reg;
        emu::registerAllSystems(reg);
        return reg;
    }();
    return r;
}

std::unique_ptr<emu::ISystem> boot(const emu::SystemDescriptor& d)
{
    auto system = d.create();
    REQUIRE(system != nullptr);
    const auto result = system->loadRom({}, {});
    INFO(result.error);
    REQUIRE(result.ok);
    return system;
}

// Deterministic pseudo-random input so every run presses the same buttons.
emu::InputState scriptedInput(const emu::ISystem& system, int frame)
{
    emu::InputState in;
    const std::size_t count = system.info().input.buttons.size();
    std::uint64_t x = static_cast<std::uint64_t>(frame / 7) * 0x9E3779B97F4A7C15ull;
    x ^= x >> 29;
    for (std::size_t b = 0; b < count; ++b)
        in.set(b, (x >> (b * 3)) & 1u);
    return in;
}

struct Trace {
    std::vector<std::uint64_t> frames;
    std::uint64_t audio = emu::fnv1a64({});
    bool operator==(const Trace&) const = default;
};

Trace run(emu::ISystem& system, int firstFrame, int count)
{
    Trace t;
    std::vector<std::int16_t> buf(1 << 16);
    for (int f = firstFrame; f < firstFrame + count; ++f) {
        system.setInput(0, scriptedInput(system, f));
        system.runFrame();
        t.frames.push_back(emu::hashFrame(system.frame()));
        while (const std::size_t n = system.readAudio(buf))
            t.audio = emu::fnv1a64({reinterpret_cast<const std::uint8_t*>(buf.data()), n * 2}, t.audio);
    }
    return t;
}

template <class Fn>
void forEachBootableSystem(Fn&& fn)
{
    for (const auto& d : registry().all()) {
        if (!d.romOptional)
            continue; // TODO(phase 1+): run these with test ROMs
        DYNAMIC_SECTION(d.id) { fn(d); }
    }
}

} // namespace

TEST_CASE("systems report sane metadata")
{
    REQUIRE_FALSE(registry().all().empty());
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        const auto& info = system->info();
        CHECK(info.id == d.id);
        CHECK(info.video.width > 0);
        CHECK(info.video.height > 0);
        CHECK(info.video.fps > 0);
        CHECK((info.audio.channels == 1 || info.audio.channels == 2));
        CHECK(info.audio.sampleRate > 0);
        CHECK(info.input.ports >= 1);
        CHECK(info.input.buttons.size() <= emu::InputLayout::kMaxButtons);
    });
}

TEST_CASE("frames stay within the advertised size and audio keeps pace")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        const auto& info = system->info();
        std::vector<std::int16_t> buf(1 << 16);
        std::size_t samples = 0;
        constexpr int kFrames = 120;
        for (int f = 0; f < kFrames; ++f) {
            system->runFrame();
            const auto frame = system->frame();
            REQUIRE(frame.pixels != nullptr);
            REQUIRE(frame.width > 0);
            REQUIRE(frame.width <= info.video.width);
            REQUIRE(frame.height <= info.video.height);
            REQUIRE(frame.pitch >= frame.width);
            while (const std::size_t n = system->readAudio(buf))
                samples += n;
        }
        const double expected = kFrames * info.audio.sampleRate * info.audio.channels / info.video.fps;
        CHECK(static_cast<double>(samples) > expected * 0.98);
        CHECK(static_cast<double>(samples) < expected * 1.02);
    });
}

TEST_CASE("emulation is deterministic")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto a = boot(d);
        auto b = boot(d);
        CHECK(run(*a, 0, 200) == run(*b, 0, 200));
    });
}

TEST_CASE("save states round-trip exactly")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto original = boot(d);
        run(*original, 0, 100);
        const auto state = emu::saveSystemState(*original);
        const Trace expected = run(*original, 100, 200);

        auto restored = boot(d);
        run(*restored, 0, 13); // diverge first so a no-op load would be caught
        emu::loadSystemState(*restored, state);
        CHECK(run(*restored, 100, 200) == expected);
    });
}

TEST_CASE("a corrupt save state is rejected and leaves the system untouched")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        run(*system, 0, 50);
        const auto before = emu::saveSystemState(*system);

        auto truncated = before;
        truncated.resize(truncated.size() - 1);
        CHECK_THROWS_AS(emu::loadSystemState(*system, truncated), emu::StateError);

        auto wrongMagic = before;
        wrongMagic[0] ^= 0xFF;
        CHECK_THROWS_AS(emu::loadSystemState(*system, wrongMagic), emu::StateError);

        CHECK(emu::saveSystemState(*system) == before);
    });
}
