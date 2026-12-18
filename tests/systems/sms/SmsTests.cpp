// Master System / Game Gear behaviour, checked with the hand-assembled conformance program
// (tests/roms/sms/conformance.txt), small synthetic cartridges for the mappers, and the SMS
// port of ZEXALL (maxim-zhao/zexall-sms, GPL-2.0; downloaded at configure time with
// EMU_FETCH_TEST_ROMS, never committed), which reports through the SDSC debug console.

#include "SmsSystem.h"

#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using emu::systems::sms::SmsSystem;
using emu::systems::sms::Z80Bus;

namespace {

// RAM used by the conformance program.
constexpr std::uint16_t kFrameCounter = 0xC000;
constexpr std::uint16_t kSpriteX = 0xC002;
constexpr std::uint16_t kSpriteY = 0xC003;
constexpr std::uint16_t kPausePresses = 0xC005;
// Frames the conformance program needs to clear VRAM and turn on the display and interrupts.
constexpr int kStartupFrames = 30;

std::vector<std::uint8_t> conformanceRom()
{
    const auto rom = emu::readFile(std::filesystem::path(EMU_TEST_ROM_DIR) / "sms" / "conformance.sms");
    REQUIRE(rom.has_value());
    return *rom;
}

void boot(SmsSystem& sms, const std::vector<std::uint8_t>& rom)
{
    const auto loaded = sms.loadRom(rom, {});
    INFO(loaded.error);
    REQUIRE(loaded.ok);
}

void runFrames(SmsSystem& sms, int frames, std::uint64_t buttons = 0)
{
    emu::InputState input;
    input.buttons = buttons;
    sms.setInput(0, input);
    for (int i = 0; i < frames; ++i)
        sms.runFrame();
}

constexpr std::uint64_t bit(SmsSystem::Button b) { return std::uint64_t{1} << b; }

// A cartridge of `banks` 16 KB banks, each filled with its own number.
std::vector<std::uint8_t> bankedRom(int banks)
{
    std::vector<std::uint8_t> rom(static_cast<std::size_t>(banks) * 0x4000);
    for (std::size_t i = 0; i < rom.size(); ++i)
        rom[i] = static_cast<std::uint8_t>(i / 0x4000);
    rom[0] = 0x18; // JR $0000: keep the CPU busy in the fixed first kilobyte
    rom[1] = 0xFE;
    return rom;
}

} // namespace

TEST_CASE("SMS: the frame interrupt runs once per frame", "[sms]")
{
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, conformanceRom());
    runFrames(sms, kStartupFrames);
    const int before = sms.peek(kFrameCounter);
    runFrames(sms, 60);
    CHECK(((sms.peek(kFrameCounter) - before) & 0xFF) == 60);
    CHECK(sms.frame().width == 256);
    CHECK(sms.frame().height == 192);
}

TEST_CASE("SMS: controller 1 moves the conformance sprite", "[sms]")
{
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, conformanceRom());
    runFrames(sms, kStartupFrames);
    const int x = sms.peek(kSpriteX), y = sms.peek(kSpriteY);
    runFrames(sms, 20, bit(SmsSystem::Right) | bit(SmsSystem::Up));
    runFrames(sms, 2);
    CHECK(sms.peek(kSpriteX) == ((x + 20) & 0xFF));
    CHECK(sms.peek(kSpriteY) == ((y - 20) & 0xFF));

    SECTION("opposite directions cancel out")
    {
        runFrames(sms, 10, bit(SmsSystem::Left) | bit(SmsSystem::Right));
        CHECK(sms.peek(kSpriteX) == ((x + 20) & 0xFF));
    }
}

TEST_CASE("SMS: the Pause button triggers one NMI per press", "[sms]")
{
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, conformanceRom());
    runFrames(sms, kStartupFrames);
    runFrames(sms, 10, bit(SmsSystem::Pause)); // held: still one press
    runFrames(sms, 5);
    runFrames(sms, 3, bit(SmsSystem::Pause));
    runFrames(sms, 2);
    CHECK(sms.peek(kPausePresses) == 2);
}

TEST_CASE("Game Gear: Start is a button on port 0, not an NMI", "[sms][gg]")
{
    SmsSystem gg(SmsSystem::Model::GameGear);
    boot(gg, conformanceRom());
    runFrames(gg, kStartupFrames);
    runFrames(gg, 10, bit(SmsSystem::Pause));
    CHECK(gg.peek(kPausePresses) == 0);
    CHECK(gg.frame().width == 160);
    CHECK(gg.frame().height == 144);
}

TEST_CASE("SMS: Sega mapper", "[sms]")
{
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, bankedRom(8));
    REQUIRE(sms.mapper() == SmsSystem::Mapper::Sega);
    Z80Bus bus{&sms};

    // Power-on mapping: banks 0, 1, 2.
    CHECK(sms.peek(0x0400) == 0);
    CHECK(sms.peek(0x4000) == 1);
    CHECK(sms.peek(0x8000) == 2);

    bus.write(0xFFFD, 5);
    bus.write(0xFFFE, 6);
    bus.write(0xFFFF, 7);
    CHECK(sms.peek(0x0000) == 0x18); // the first kilobyte stays put
    CHECK(sms.peek(0x0400) == 5);
    CHECK(sms.peek(0x4000) == 6);
    CHECK(sms.peek(0x8000) == 7);
    CHECK(sms.peek(0xDFFF) == 7); // the mapper registers are also RAM ($FFFF mirrored at $DFFF)

    bus.write(0xFFFF, 9); // bank numbers wrap around the ROM size
    CHECK(sms.peek(0x8000) == 1);

    SECTION("cartridge RAM in slot 2")
    {
        bus.write(0xFFFC, 0x08);
        bus.write(0x8123, 0xAB);
        CHECK(sms.peek(0x8123) == 0xAB);
        bus.write(0xFFFC, 0x0C); // second RAM bank
        CHECK(sms.peek(0x8123) == 0x00);
        bus.write(0x8123, 0xCD);
        bus.write(0xFFFC, 0x00); // back to ROM
        CHECK(sms.peek(0x8123) == 1);
        CHECK(sms.batteryRam()[0x0123] == 0xAB);
        CHECK(sms.batteryRam()[0x4123] == 0xCD);
    }

    SECTION("RAM is mirrored at $E000")
    {
        bus.write(0xC010, 0x42);
        CHECK(sms.peek(0xE010) == 0x42);
    }
}

TEST_CASE("SMS: Codemasters mapper", "[sms]")
{
    auto rom = bankedRom(8);
    rom[0x7FE6] = 0x34; // checksum and its complement: how Codemasters cartridges are detected
    rom[0x7FE7] = 0x12;
    rom[0x7FE8] = 0xCC;
    rom[0x7FE9] = 0xED;
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, rom);
    REQUIRE(sms.mapper() == SmsSystem::Mapper::Codemasters);
    Z80Bus bus{&sms};

    CHECK(sms.peek(0x0400) == 0);
    CHECK(sms.peek(0x4000) == 1);
    CHECK(sms.peek(0x8400) == 0);
    bus.write(0x0000, 3);
    bus.write(0x4000, 4);
    bus.write(0x8000, 5);
    CHECK(sms.peek(0x0400) == 3); // no fixed first kilobyte
    CHECK(sms.peek(0x4000) == 4);
    CHECK(sms.peek(0x8400) == 5);
}

TEST_CASE("SMS: a 512-byte copier header is skipped", "[sms]")
{
    auto rom = bankedRom(2);
    rom.insert(rom.begin(), 512, 0xEE);
    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, rom);
    CHECK(sms.peek(0x0000) == 0x18);
    CHECK(sms.peek(0x4000) == 1);
}

// --- SG-1000 ----------------------------------------------------------------------------

namespace {

std::vector<std::uint8_t> sgConformanceRom()
{
    const auto rom = emu::readFile(std::filesystem::path(EMU_TEST_ROM_DIR) / "sg" / "conformance.sg");
    REQUIRE(rom.has_value());
    return *rom;
}

} // namespace

TEST_CASE("SG-1000: the conformance program runs on the TMS9918A", "[sms][sg]")
{
    SmsSystem sg(SmsSystem::Model::Sg1000);
    boot(sg, sgConformanceRom());
    CHECK(sg.vdp().tms9918());
    runFrames(sg, kStartupFrames);
    CHECK(sg.frame().width == 256);
    CHECK(sg.frame().height == 192);

    SECTION("one frame interrupt per frame")
    {
        const int before = sg.peek(kFrameCounter);
        runFrames(sg, 60);
        CHECK(((sg.peek(kFrameCounter) - before) & 0xFF) == 60);
    }
    SECTION("controller 1 moves the sprite")
    {
        const int x = sg.peek(kSpriteX), y = sg.peek(kSpriteY);
        runFrames(sg, 20, bit(SmsSystem::Left) | bit(SmsSystem::Down));
        runFrames(sg, 2);
        CHECK(sg.peek(kSpriteX) == ((x - 20) & 0xFF));
        CHECK(sg.peek(kSpriteY) == ((y + 20) & 0xFF));
    }
    SECTION("Pause is an NMI")
    {
        runFrames(sg, 5, bit(SmsSystem::Pause));
        runFrames(sg, 5);
        CHECK(sg.peek(kPausePresses) == 1);
    }
    SECTION("the picture uses the TMS9918 palette")
    {
        // The name table fill counts rows and columns down, so the cell in row r, column c
        // holds pattern ((56 - r - c) & 3) * 8: row 0, column 3 is pattern 8, solid colour 7
        // (cyan).
        const auto frame = sg.frame();
        CHECK(frame.row(2)[3 * 8 + 2] == emu::rgb(0x42, 0xEB, 0xF5));
    }
}

TEST_CASE("SG-1000: memory map", "[sms][sg]")
{
    SmsSystem sg(SmsSystem::Model::Sg1000);
    Z80Bus bus{&sg};

    SECTION("1 KB of RAM, mirrored; no mapper registers")
    {
        boot(sg, bankedRom(2));
        REQUIRE(sg.mapper() == SmsSystem::Mapper::None);
        bus.write(0xC010, 0x42);
        CHECK(sg.peek(0xC410) == 0x42);
        CHECK(sg.peek(0xFC10) == 0x42);
        bus.write(0xFFFF, 0x05); // RAM, not a bank register
        CHECK(sg.peek(0xC3FF) == 0x05);
        CHECK(sg.peek(0x4000) == 1);
    }
    SECTION("cartridges of up to 32 KB get 8 KB of RAM at $8000")
    {
        boot(sg, bankedRom(2));
        bus.write(0x8005, 0x77);
        CHECK(sg.peek(0x8005) == 0x77);
        CHECK(sg.peek(0xA005) == 0x77); // mirrored over $8000-$BFFF
        CHECK(sg.batteryRam().empty());  // not battery-backed
    }
    SECTION("48 KB cartridges are ROM up to $BFFF")
    {
        boot(sg, bankedRom(3));
        bus.write(0x8005, 0x77);
        CHECK(sg.peek(0x8005) == 2);
    }
}

namespace {

std::optional<std::filesystem::path> zexallSms()
{
    if (const char* env = std::getenv("EMU_SMS_TEST_ROM_DIR"); env && *env)
        return emu::pathFromUtf8(env) / "zexall.sms";
#ifdef EMU_SMS_TEST_ROM_DIR
    return emu::pathFromUtf8(EMU_SMS_TEST_ROM_DIR) / "zexall.sms";
#else
    return std::nullopt;
#endif
}

} // namespace

#if defined(NDEBUG)
TEST_CASE("SMS: zexall-sms passes", "[sms][slow][zexall-sms]")
#else
// Over 13,000 emulated seconds: hidden in debug builds, run it with "[zexall-sms]".
TEST_CASE("SMS: zexall-sms passes", "[.][slow][zexall-sms]")
#endif
{
    const auto path = zexallSms();
    if (!path)
        SKIP("zexall-sms not downloaded (configure with -DEMU_FETCH_TEST_ROMS=ON)");
    const auto rom = emu::readFile(*path);
    INFO("missing " << path->string());
    REQUIRE(rom.has_value());

    SmsSystem sms(SmsSystem::Model::MasterSystem);
    boot(sms, *rom);
    // About 790,000 frames on hardware; stop early once it reports.
    constexpr int kMaxFrames = 1'200'000;
    int frame = 0;
    for (; frame < kMaxFrames; ++frame) {
        sms.runFrame();
        if ((frame & 1023) == 0 && sms.debugConsole().find("Tests complete") != std::string::npos)
            break;
    }
    const std::string& log = sms.debugConsole();
    INFO(log);
    CHECK(log.find("Tests complete") != std::string::npos);
    CHECK(log.find("expected") == std::string::npos);
}
