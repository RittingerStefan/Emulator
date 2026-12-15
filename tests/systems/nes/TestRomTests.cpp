// Runs NES test ROMs from https://github.com/christopherpow/nes-test-roms (downloaded at
// configure time with EMU_FETCH_TEST_ROMS, pinned; never committed).
//
// Two kinds of ROM:
// * blargg's newer tests report through memory: $6001-$6003 hold the signature DE B0 61,
//   $6000 is $80 while running, $81 when the test wants the reset button pressed, and the
//   final result code otherwise (0 = passed); $6004 holds a text log.
// * older tests only draw their result. Their final frames were checked by eye and are
//   compared by hash; set EMU_TEST_DUMP=<folder> to get them as .ppm images.

#include "NesSystem.h"

#include "emu/Util.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>

using emu::systems::nes::NesSystem;

namespace {

std::optional<std::filesystem::path> romDir()
{
    if (const char* env = std::getenv("EMU_NES_TEST_ROM_DIR"); env && *env)
        return emu::pathFromUtf8(env);
#ifdef EMU_NES_TEST_ROM_DIR
    return emu::pathFromUtf8(EMU_NES_TEST_ROM_DIR);
#else
    return std::nullopt;
#endif
}

struct Outcome {
    bool reported = false; // the ROM used the $6000 protocol
    int status = -1;
    std::string text;
    std::uint64_t frameHash = 0;
};

std::string readText(NesSystem& nes)
{
    std::string text;
    for (std::uint16_t a = 0x6004; a < 0x7000; ++a) {
        const char c = static_cast<char>(nes.peek(a));
        if (c == 0)
            break;
        text += c;
    }
    return text;
}

Outcome runRom(const std::string& name, int maxFrames)
{
    const auto dir = romDir();
    REQUIRE(dir.has_value());
    const auto path = *dir / emu::pathFromUtf8(name);
    const auto rom = emu::readFile(path);
    INFO("missing " << path.string());
    REQUIRE(rom.has_value());

    NesSystem nes;
    const auto loaded = nes.loadRom(*rom, {});
    INFO(loaded.error);
    REQUIRE(loaded.ok);

    Outcome out;
    int resetCountdown = -1;
    bool resetPressed = false; // until the ROM changes $6000, $81 is still the old request
    for (int frame = 0; frame < maxFrames; ++frame) {
        nes.runFrame();
        const bool signature = nes.peek(0x6001) == 0xDE && nes.peek(0x6002) == 0xB0 && nes.peek(0x6003) == 0x61;
        if (!signature)
            continue;
        out.reported = true;
        const std::uint8_t status = nes.peek(0x6000);
        if (status != 0x81)
            resetPressed = false;
        if (status == 0x81 && !resetPressed) {
            if (resetCountdown < 0) {
                resetCountdown = 6; // "press reset" (at least 100 ms later)
            } else if (--resetCountdown == 0) {
                nes.reset(false);
                resetCountdown = -1;
                resetPressed = true;
            }
        } else if (status < 0x80) {
            out.status = status;
            // Let the ROM finish printing before taking the picture.
            for (int extra = 0; extra < 10; ++extra)
                nes.runFrame();
            break;
        }
    }
    out.text = readText(nes);
    out.frameHash = emu::hashFrame(nes.frame());

    if (const char* dump = std::getenv("EMU_TEST_DUMP")) {
        std::string file = name;
        for (char& c : file)
            if (c == '/' || c == '\\')
                c = '_';
        emu::writePpm(std::filesystem::path(dump) / (file + ".ppm"), nes.frame());
    }
    return out;
}

void requireRomDir()
{
    if (!romDir())
        SKIP("NES test ROMs not downloaded (configure with -DEMU_FETCH_TEST_ROMS=ON)");
}

void checkBlargg(const std::string& name, int maxFrames = 60 * 60)
{
    DYNAMIC_SECTION(name)
    {
        const Outcome o = runRom(name, maxFrames);
        INFO(name << ":\n" << o.text);
        REQUIRE(o.reported);
        CHECK(o.status == 0);
    }
}

void checkScreen(const std::string& name, int frames, std::uint64_t expected)
{
    DYNAMIC_SECTION(name)
    {
        const Outcome o = runRom(name, frames);
        if (expected == 0)
            WARN(name << ": no expected hash recorded yet; actual 0x" << std::hex << o.frameHash);
        else
            CHECK(o.frameHash == expected);
    }
}

} // namespace

TEST_CASE("nes: blargg CPU tests", "[nes][testrom]")
{
    requireRomDir();
    checkBlargg("instr_test-v5/all_instrs.nes");
    checkBlargg("instr_misc/instr_misc.nes");
    checkBlargg("instr_timing/instr_timing.nes");
    checkBlargg("cpu_interrupts_v2/cpu_interrupts.nes");
    checkScreen("cpu_dummy_reads/cpu_dummy_reads.nes", 120, 0x96f5b11c16cb2b9f); // "Passed"
    checkBlargg("cpu_dummy_writes/cpu_dummy_writes_oam.nes");
    checkBlargg("cpu_dummy_writes/cpu_dummy_writes_ppumem.nes");
    checkBlargg("cpu_exec_space/test_cpu_exec_space_ppuio.nes");
    checkBlargg("cpu_exec_space/test_cpu_exec_space_apu.nes");
}

TEST_CASE("nes: blargg PPU tests", "[nes][testrom]")
{
    requireRomDir();
    checkBlargg("ppu_vbl_nmi/ppu_vbl_nmi.nes");
    checkBlargg("ppu_open_bus/ppu_open_bus.nes");
    checkBlargg("ppu_read_buffer/test_ppu_read_buffer.nes");
    checkBlargg("oam_read/oam_read.nes");
    checkBlargg("oam_stress/oam_stress.nes");
}

TEST_CASE("nes: blargg APU tests", "[nes][testrom]")
{
    requireRomDir();
    checkBlargg("apu_test/apu_test.nes");
    checkBlargg("apu_reset/4015_cleared.nes");
    checkBlargg("apu_reset/4017_timing.nes");
    checkBlargg("apu_reset/4017_written.nes");
    checkBlargg("apu_reset/irq_flag_cleared.nes");
    checkBlargg("apu_reset/len_ctrs_enabled.nes");
    checkBlargg("apu_reset/works_immediately.nes");
}

TEST_CASE("nes: MMC3 tests", "[nes][testrom]")
{
    requireRomDir();
    checkBlargg("mmc3_test_2/rom_singles/1-clocking.nes");
    checkBlargg("mmc3_test_2/rom_singles/2-details.nes");
    checkBlargg("mmc3_test_2/rom_singles/3-A12_clocking.nes");
    checkBlargg("mmc3_test_2/rom_singles/4-scanline_timing.nes");
    checkBlargg("mmc3_test_2/rom_singles/5-MMC3.nes");
}
