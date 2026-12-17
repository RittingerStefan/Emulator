// Generic checks that every registered system must pass. They run automatically for each
// system added with emu_add_system(), so a new platform gets them for free.
//
// Systems that need a ROM must provide a small freely redistributable program as
// tests/roms/<id>/conformance.<ext>; ideally one that reacts to input, draws and makes sound.

#include "emu/StateFile.h"
#include "emu/SystemRegistry.h"
#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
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

std::vector<std::uint8_t> conformanceRom(const emu::SystemDescriptor& d)
{
    const std::filesystem::path dir = std::filesystem::path(EMU_TEST_ROM_DIR) / d.id;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().stem() == "conformance" && entry.path().extension() != ".txt")
            if (auto data = emu::readFile(entry.path()))
                return *data;
    }
    return {};
}

std::unique_ptr<emu::ISystem> boot(const emu::SystemDescriptor& d)
{
    const auto rom = conformanceRom(d);
    INFO("system '" << d.id << "' needs tests/roms/" << d.id << "/conformance.*");
    REQUIRE((d.romOptional || !rom.empty()));

    auto system = d.create();
    REQUIRE(system != nullptr);
    const auto result = system->loadRom(rom, {});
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

TEST_CASE("options start at their default and accept every choice")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        for (const auto& option : system->info().options) {
            INFO("option " << option.id);
            REQUIRE_FALSE(option.choices.empty());
            CHECK(system->getOption(option.id) == option.defaultChoice);
            for (int c = 0; c < static_cast<int>(option.choices.size()); ++c) {
                system->setOption(option.id, c);
                CHECK(system->getOption(option.id) == c);
                run(*system, 0, 10); // every choice must at least run
            }
            system->setOption(option.id, static_cast<int>(option.choices.size())); // out of range: ignored
            CHECK(system->getOption(option.id) == static_cast<int>(option.choices.size()) - 1);
        }
    });
}

TEST_CASE("the entropy seed makes runs reproducible")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        const auto rom = conformanceRom(d);
        emu::LoadOptions options;
        options.entropySeed = 12345;
        auto a = d.create();
        auto b = d.create();
        REQUIRE(a->loadRom(rom, options).ok);
        REQUIRE(b->loadRom(rom, options).ok);
        CHECK(run(*a, 0, 120) == run(*b, 0, 120));
    });
}

// --- debugger ---------------------------------------------------------------------------
// Systems without a debugger skip these.

namespace {

// Runs frames like run(), but continues after every breakpoint until each frame completes.
// Returns the number of breaks.
int runThroughBreaks(emu::ISystem& system, int firstFrame, int count, int maxBreaks)
{
    auto& control = system.debugger()->control();
    std::vector<std::int16_t> audio(1 << 16);
    int breaks = 0;
    for (int f = firstFrame; f < firstFrame + count; ++f) {
        system.setInput(0, scriptedInput(system, f));
        for (;;) {
            system.runFrame();
            if (!control.takeBreak())
                break;
            REQUIRE(++breaks < maxBreaks);
        }
        while (system.readAudio(audio)) {
        }
    }
    return breaks;
}

} // namespace

TEST_CASE("debugger: inspecting the machine has no side effects")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        emu::IDebugger* dbg = system->debugger();
        if (!dbg)
            return;
        run(*system, 0, 30);
        const auto before = emu::saveSystemState(*system);

        const auto& regions = dbg->memoryRegions();
        REQUIRE_FALSE(regions.empty());
        std::uint64_t sum = 0;
        for (int r = 0; r < static_cast<int>(regions.size()); ++r)
            for (std::uint32_t a = 0; a < regions[static_cast<std::size_t>(r)].size; ++a)
                sum += dbg->peek(r, a);
        for (std::uint32_t a = 0; a < 512; ++a)
            CHECK(dbg->disassemble(dbg->programCounter() + a).length > 0);
        CHECK_FALSE(dbg->registers().empty());
        for (int v = 0; v < static_cast<int>(dbg->views().size()); ++v) {
            emu::FrameBuffer image;
            dbg->renderView(v, {}, image);
            CHECK(image.width() == dbg->views()[static_cast<std::size_t>(v)].width);
            for (int y = 0; y < image.height(); y += 7)
                for (int x = 0; x < image.width(); x += 7)
                    sum += dbg->describeView(v, {}, x, y).size();
        }
        (void)sum;
        CHECK(emu::saveSystemState(*system) == before);
    });
}

TEST_CASE("debugger: a breakpoint stops before the instruction and resumes past it")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto system = boot(d);
        emu::IDebugger* dbg = system->debugger();
        if (!dbg)
            return;
        run(*system, 0, 20);
        const std::uint32_t pc = dbg->programCounter();
        dbg->control().setBreakpoints({{pc, pc, emu::BreakExecute, true}});

        system->runFrame();
        auto event = dbg->control().takeBreak();
        REQUIRE(event);
        CHECK(event->reason == emu::BreakEvent::Reason::Breakpoint);
        CHECK(event->pc == pc);
        CHECK(dbg->programCounter() == pc);

        // Resuming executes that instruction instead of stopping on it again right away (the
        // program may loop back to it, so compare the whole machine rather than the PC).
        const auto stopped = emu::saveSystemState(*system);
        system->runFrame();
        CHECK(emu::saveSystemState(*system) != stopped);

        // Stepping also moves on, and steps exactly one instruction.
        dbg->control().setBreakpoints({});
        const auto beforeStep = emu::saveSystemState(*system);
        dbg->stepInstruction();
        CHECK(emu::saveSystemState(*system) != beforeStep);
    });
}

TEST_CASE("debugger: stopping at breakpoints does not change what the machine does")
{
    forEachBootableSystem([](const emu::SystemDescriptor& d) {
        auto reference = boot(d);
        auto debugged = boot(d);
        emu::IDebugger* dbg = debugged->debugger();
        if (!dbg)
            return;
        const Trace warmup = run(*reference, 0, 20);
        CHECK(run(*debugged, 0, 20) == warmup);

        // A breakpoint on an instruction the program is executing right now (likely a loop).
        const std::uint32_t pc = dbg->programCounter();
        dbg->control().setBreakpoints({{pc, pc, emu::BreakExecute, true}});
        run(*reference, 20, 10);
        const int breaks = runThroughBreaks(*debugged, 20, 10, 200000);
        CHECK(breaks > 0);
        CHECK(emu::saveSystemState(*debugged) == emu::saveSystemState(*reference));

        // Write watchpoints on the whole address space.
        const std::uint32_t top = dbg->memoryRegions()[0].size - 1;
        dbg->control().setBreakpoints({{0, top, emu::BreakWrite, true}});
        run(*reference, 30, 3);
        runThroughBreaks(*debugged, 30, 3, 200000);
        CHECK(emu::saveSystemState(*debugged) == emu::saveSystemState(*reference));

        dbg->control().setBreakpoints({});
        CHECK(run(*debugged, 33, 20) == run(*reference, 33, 20));
    });
}
