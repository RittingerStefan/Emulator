#include "emu/SystemRegistry.h"

#include <catch2/catch_test_macros.hpp>

#include <array>

namespace {

// Minimal system used only to give the registry something to create.
class DummySystem final : public emu::ISystem {
public:
    const emu::SystemInfo& info() const override { return info_; }
    emu::LoadResult loadRom(std::span<const std::uint8_t>, const emu::LoadOptions&) override { return {}; }
    void reset(bool) override {}
    void runFrame() override {}
    void setInput(int, const emu::InputState&) override {}
    emu::FrameView frame() const override { return {}; }
    std::size_t readAudio(std::span<std::int16_t>) override { return 0; }
    void saveState(emu::StateWriter&) const override {}
    void loadState(emu::StateReader&) override {}

private:
    emu::SystemInfo info_;
};

emu::SystemDescriptor makeDescriptor(std::string id, std::vector<std::string> extensions)
{
    emu::SystemDescriptor d;
    d.id = std::move(id);
    d.name = d.id;
    d.extensions = std::move(extensions);
    d.create = [] { return std::make_unique<DummySystem>(); };
    return d;
}

} // namespace

TEST_CASE("registry finds systems by id")
{
    emu::SystemRegistry registry;
    registry.add(makeDescriptor("alpha", {".a"}));
    registry.add(makeDescriptor("beta", {".b"}));

    REQUIRE(registry.find("beta") != nullptr);
    CHECK(registry.find("beta")->id == "beta");
    CHECK(registry.find("gamma") == nullptr);
}

TEST_CASE("registry rejects duplicate ids and missing factories")
{
    emu::SystemRegistry registry;
    registry.add(makeDescriptor("alpha", {".a"}));
    CHECK_THROWS(registry.add(makeDescriptor("alpha", {".x"})));

    emu::SystemDescriptor noFactory;
    noFactory.id = "nofactory";
    CHECK_THROWS(registry.add(noFactory));
}

TEST_CASE("detection matches extensions case-insensitively")
{
    emu::SystemRegistry registry;
    registry.add(makeDescriptor("alpha", {".AbC"}));

    CHECK(registry.detect({}, ".abc") == registry.find("alpha"));
    CHECK(registry.detect({}, ".ABC") == registry.find("alpha"));
    CHECK(registry.detect({}, ".nes") == nullptr);
}

TEST_CASE("a header match beats an extension match")
{
    emu::SystemRegistry registry;
    registry.add(makeDescriptor("byext", {".rom"}));

    auto header = makeDescriptor("byheader", {".rom"});
    header.probe = [](std::span<const std::uint8_t> rom, std::string_view) {
        const bool magic = rom.size() >= 2 && rom[0] == 'H' && rom[1] == 'I';
        return magic ? emu::ProbeScore::Header : emu::ProbeScore::No;
    };
    registry.add(header);

    const std::array<std::uint8_t, 2> withMagic{'H', 'I'};
    const std::array<std::uint8_t, 2> without{'X', 'X'};
    CHECK(registry.detect(withMagic, ".rom")->id == "byheader");
    CHECK(registry.detect(without, ".rom")->id == "byext");
}
