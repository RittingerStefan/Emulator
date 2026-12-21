// TIA video: line timing, playfield, object positioning, HMOVE, collisions and inputs. The
// expected positions are the documented hardware ones (TIA Hardware Notes): an object reset at
// visible pixel x appears at x+5 (players) or x+4 (missiles, ball), at 3 / 2 after a reset in
// HBLANK, and double / quad width players one pixel further right.

#include "Tia.h"
#include "emu/State.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using emu::systems::atari2600::Tia;

namespace {

enum : std::uint8_t {
    VSYNC = 0x00, VBLANK = 0x01, WSYNC = 0x02, RSYNC = 0x03, NUSIZ0 = 0x04, COLUP0 = 0x06,
    COLUP1 = 0x07, COLUPF = 0x08, COLUBK = 0x09, CTRLPF = 0x0A, REFP0 = 0x0B, PF0 = 0x0D,
    PF1 = 0x0E, PF2 = 0x0F, RESP0 = 0x10, RESP1 = 0x11, RESM0 = 0x12, RESBL = 0x14, GRP0 = 0x1B,
    GRP1 = 0x1C, ENAM0 = 0x1D, ENABL = 0x1F, HMP0 = 0x20, VDELP0 = 0x25, RESMP0 = 0x28,
    HMOVE = 0x2A, HMCLR = 0x2B, CXCLR = 0x2C,
};
// Read registers.
enum : std::uint8_t { CXM0P = 0x0, CXP0FB = 0x2, CXPPMM = 0x7, INPT0 = 0x8, INPT4 = 0xC };

constexpr std::uint8_t kBg = 0x00, kPf = 0x1E, kP0 = 0x44, kP1 = 0x86;

struct Bench {
    Tia tia;

    Bench()
    {
        tia.write(VBLANK, 0);
        tia.write(COLUBK, kBg);
        tia.write(COLUPF, kPf);
        tia.write(COLUP0, kP0);
        tia.write(COLUP1, kP1);
        tia.tick();
    }
    void clocks(int n)
    {
        for (int i = 0; i < n; ++i)
            tia.tick();
    }
    // Runs until the given frame line and horizontal counter (visible pixel x = hctr - 68).
    void at(int line, int hctr)
    {
        while (tia.frameLine() != line || tia.hcounter() != hctr)
            tia.tick();
    }
    void finishLine(int line) { at(line + 1, 0); }
    // The frame-buffer row for a frame line (written once the line has been drawn).
    std::string row(int line) const
    {
        // One character per pixel: '.' background, 'F' playfield colour, '0' / '1' player
        // colours, '?' anything else (black comb pixels show as '.' because kBg is black).
        std::string s;
        const auto frame = tia.picture();
        const auto* px = frame.row(line - tia.topLine());
        for (int x = 0; x < Tia::kWidth; ++x) {
            const auto p = px[x];
            s += p == Tia::colour(kBg) ? '.' : p == Tia::colour(kPf) ? 'F' : p == Tia::colour(kP0) ? '0' : p == Tia::colour(kP1) ? '1' : '?';
        }
        return s;
    }
};

constexpr int kLine = 30; // a line inside the visible window

// First and last+1 pixel of the first run of `c` in a row string.
std::pair<int, int> run(const std::string& s, char c, std::size_t from = 0)
{
    const auto a = s.find(c, from);
    if (a == std::string::npos)
        return {-1, -1};
    const auto b = s.find_first_not_of(c, a);
    return {static_cast<int>(a), static_cast<int>(b == std::string::npos ? s.size() : b)};
}

} // namespace

TEST_CASE("TIA: line timing, WSYNC and RSYNC", "[tia]")
{
    Tia tia;
    REQUIRE(tia.hcounter() == 0);
    for (int i = 0; i < Tia::kClocksPerLine; ++i)
        tia.tick();
    CHECK(tia.hcounter() == 0);
    CHECK(tia.frameLine() == 1);

    for (int i = 0; i < 30; ++i)
        tia.tick();
    tia.write(WSYNC, 0);
    CHECK(tia.rdyLow());
    int waited = 0;
    while (tia.rdyLow()) {
        tia.tick();
        ++waited;
    }
    CHECK(waited == Tia::kClocksPerLine - 30);
    CHECK(tia.hcounter() == 0);

    tia.write(RSYNC, 0);
    CHECK(tia.hcounter() == Tia::kClocksPerLine - 3);
    tia.tick();
    tia.tick();
    tia.tick();
    CHECK(tia.hcounter() == 0);
}

TEST_CASE("TIA: VSYNC frames the picture", "[tia]")
{
    Tia tia;
    for (int i = 0; i < 100 * Tia::kClocksPerLine; ++i)
        tia.tick();
    CHECK_FALSE(tia.frameDone());
    tia.write(VSYNC, 0x02);
    CHECK(tia.frameDone());
    CHECK(tia.linesInLastFrame() == 100);
    tia.clearFrameDone();
    for (int i = 0; i < 3 * Tia::kClocksPerLine; ++i)
        tia.tick();
    tia.write(VSYNC, 0x00);
    CHECK(tia.frameLine() == 0);

    // Without VSYNC a frame still ends after kMaxLines lines.
    for (int i = 0; i < Tia::kMaxLines * Tia::kClocksPerLine; ++i)
        tia.tick();
    CHECK(tia.frameDone());
    CHECK(tia.frameLine() == 0);
}

TEST_CASE("TIA: playfield, reflection, score mode and priority", "[tia]")
{
    Bench b;
    b.tia.write(PF0, 0x10); // pixels 0-3
    b.tia.write(PF1, 0x80); // pixels 16-19
    b.tia.write(PF2, 0x01); // pixels 48-51
    b.at(kLine, 0);
    b.finishLine(kLine);
    const std::string expected = std::string(4, 'F') + std::string(12, '.') + std::string(4, 'F') + std::string(28, '.') + std::string(4, 'F') + std::string(28, '.');
    CHECK(b.row(kLine) == expected + expected);

    b.tia.write(CTRLPF, 0x01); // reflect: the right half mirrors the left
    b.finishLine(kLine + 1);
    std::string mirrored(expected.rbegin(), expected.rend());
    CHECK(b.row(kLine + 1) == expected + mirrored);

    b.tia.write(CTRLPF, 0x02); // score mode: left half in P0's colour, right half in P1's
    b.finishLine(kLine + 2);
    std::string score = b.row(kLine + 2);
    CHECK(score.substr(0, 4) == "0000");
    CHECK(score.substr(80, 4) == "1111");

    // Priority: a player in front of the playfield normally, behind it with CTRLPF bit 2.
    b.tia.write(CTRLPF, 0x00);
    b.tia.write(PF0, 0xF0);
    b.tia.write(PF1, 0xFF);
    b.tia.write(PF2, 0xFF);
    b.at(kLine + 3, 68 + 20);
    b.tia.write(RESP0, 0);
    b.tia.write(GRP0, 0xFF);
    b.finishLine(kLine + 4);
    CHECK(b.row(kLine + 4).substr(25, 8) == "00000000");
    b.tia.write(CTRLPF, 0x04);
    b.finishLine(kLine + 5);
    CHECK(b.row(kLine + 5).substr(25, 8) == "FFFFFFFF");
}

TEST_CASE("TIA: player, missile and ball positions after a reset", "[tia]")
{
    Bench b;
    b.tia.write(GRP0, 0xFF);

    SECTION("player during the visible line: x + 5")
    {
        b.at(kLine, 68 + 40);
        b.tia.write(RESP0, 0);
        b.finishLine(kLine + 1);
        CHECK(run(b.row(kLine + 1), '0') == std::pair{45, 53});
    }
    SECTION("player during HBLANK: pixel 3")
    {
        b.at(kLine, 20);
        b.tia.write(RESP0, 0);
        b.finishLine(kLine);
        CHECK(run(b.row(kLine), '0') == std::pair{3, 11});
    }
    SECTION("missile: x + 4, on the next line")
    {
        b.tia.write(GRP0, 0);
        b.tia.write(ENAM0, 0x02);
        b.at(kLine, 68 + 40);
        b.tia.write(RESM0, 0);
        b.finishLine(kLine);
        CHECK(b.row(kLine).find('0', 40) == std::string::npos);
        b.finishLine(kLine + 1);
        CHECK(run(b.row(kLine + 1), '0') == std::pair{44, 45});
    }
    SECTION("ball: x + 4, already on the same line")
    {
        b.tia.write(GRP0, 0);
        b.tia.write(ENABL, 0x02);
        b.at(kLine, 68 + 40);
        b.tia.write(RESBL, 0);
        b.finishLine(kLine);
        CHECK(run(b.row(kLine), 'F', 40) == std::pair{44, 45});
        b.tia.write(CTRLPF, 0x30); // 8 pixels wide
        b.finishLine(kLine + 1);
        CHECK(run(b.row(kLine + 1), 'F') == std::pair{44, 52});
    }
}

TEST_CASE("TIA: NUSIZ copies, wide players and reflection", "[tia]")
{
    Bench b;
    b.at(kLine, 68 + 40);
    b.tia.write(RESP0, 0); // main copy at 45
    b.tia.write(GRP0, 0xC1); // 11000001

    b.tia.write(NUSIZ0, 0x03); // three copies, 16 apart
    b.finishLine(kLine + 1);
    const std::string r = b.row(kLine + 1);
    CHECK(r.substr(45, 8) == "00.....0");
    CHECK(r.substr(61, 8) == "00.....0");
    CHECK(r.substr(77, 8) == "00.....0");

    b.tia.write(NUSIZ0, 0x06); // three copies, 32 apart
    b.finishLine(kLine + 2);
    const std::string w = b.row(kLine + 2);
    CHECK(w.substr(45, 8) == "00.....0");
    CHECK(w.substr(77, 8) == "00.....0");
    CHECK(w.substr(109, 8) == "00.....0");
    CHECK(w.substr(61, 8) == "........");

    b.tia.write(NUSIZ0, 0x05); // double width, one pixel later
    b.finishLine(kLine + 3);
    CHECK(b.row(kLine + 3).substr(45, 18) == ".0000..........00.");

    b.tia.write(NUSIZ0, 0x07); // quad width
    b.finishLine(kLine + 4);
    CHECK(b.row(kLine + 4).substr(45, 34) == "." + std::string(8, '0') + std::string(20, '.') + std::string(4, '0') + ".");

    b.tia.write(NUSIZ0, 0x00);
    b.tia.write(REFP0, 0x08); // reflected: 10000011
    b.finishLine(kLine + 5);
    CHECK(b.row(kLine + 5).substr(45, 8) == "0.....00");
}

TEST_CASE("TIA: vertical delay", "[tia]")
{
    Bench b;
    b.at(kLine, 68 + 40);
    b.tia.write(RESP0, 0);
    b.tia.write(VDELP0, 0x01);
    b.tia.write(GRP0, 0xFF); // goes to the new register; the old one (shown) is still 0
    b.finishLine(kLine + 1);
    CHECK(run(b.row(kLine + 1), '0').first == -1);
    b.tia.write(GRP1, 0x00); // copies GRP0 new -> old
    b.finishLine(kLine + 2);
    CHECK(run(b.row(kLine + 2), '0') == std::pair{45, 53});
}

TEST_CASE("TIA: HMOVE moves objects and blanks the comb", "[tia]")
{
    Bench b;
    b.tia.write(COLUBK, 0x0E); // a visible background, so the black comb shows
    b.at(kLine, 68 + 40);
    b.tia.write(RESP0, 0);
    b.tia.write(GRP0, 0x80);

    const auto hmoveLine = [&](int line, std::uint8_t hm) {
        b.tia.write(HMP0, hm);
        b.at(line, 9); // STA WSYNC; STA HMOVE: the write lands at CPU cycle 3
        b.tia.write(HMOVE, 0);
        b.finishLine(line);
        b.tia.write(HMCLR, 0);
        b.finishLine(line + 1);
    };
    const auto playerX = [&](int line) {
        const std::string r = b.row(line);
        return static_cast<int>(r.find('0'));
    };
    const auto blackPixels = [&](int line) {
        const auto* px = b.tia.picture().row(line - b.tia.topLine());
        int n = 0;
        while (n < Tia::kWidth && px[n] == Tia::colour(0))
            ++n;
        return n;
    };

    hmoveLine(kLine + 1, 0x10); // +1 = left one pixel
    CHECK(blackPixels(kLine + 1) == 8);
    CHECK(playerX(kLine + 2) == 44);
    CHECK(blackPixels(kLine + 2) == 0);

    hmoveLine(kLine + 3, 0xF0); // -1 = right one pixel
    CHECK(playerX(kLine + 4) == 45);

    hmoveLine(kLine + 5, 0x70); // +7
    CHECK(playerX(kLine + 6) == 38);

    hmoveLine(kLine + 7, 0x80); // -8
    CHECK(playerX(kLine + 8) == 46);

    hmoveLine(kLine + 9, 0x00); // no motion, but still the comb
    CHECK(playerX(kLine + 10) == 46);
}

TEST_CASE("TIA: collisions latch until CXCLR, not during VBLANK", "[tia]")
{
    Bench b;
    b.tia.write(PF0, 0xF0); // pixels 0-15 and 80-95
    b.at(kLine, 20);
    b.tia.write(RESP0, 0); // player 0 at 3
    b.tia.write(GRP0, 0xFF);
    b.tia.write(RESM0, 0); // missile 0 at 2-3
    b.tia.write(NUSIZ0, 0x10);
    b.tia.write(ENAM0, 0x02);
    b.at(kLine, 68 + 10);
    b.tia.write(RESP1, 0); // player 1 at 15
    b.tia.write(GRP1, 0xFF);
    b.finishLine(kLine + 1);

    CHECK(b.tia.read(CXP0FB) == 0x80);  // P0-PF
    CHECK((b.tia.read(CXM0P) & 0x40));  // M0-P0
    CHECK_FALSE(b.tia.read(CXM0P) & 0x80); // M0-P1: no
    CHECK(b.tia.read(CXPPMM) == 0x00);  // P0 (3-10) and P1 (15-22) do not overlap
    CHECK(b.tia.read(0x3) & 0x80);      // P1-PF at pixel 15

    b.tia.write(CXCLR, 0);
    CHECK(b.tia.read(CXP0FB) == 0x00);
    b.tia.write(VBLANK, 0x02);
    b.finishLine(kLine + 2);
    b.finishLine(kLine + 3);
    CHECK(b.tia.read(CXP0FB) == 0x00);
    CHECK(b.tia.read(CXM0P) == 0x00);
}

TEST_CASE("TIA: fire buttons and paddle capacitors", "[tia]")
{
    Tia tia;
    CHECK(tia.read(INPT4) == 0x80);
    tia.setFireButton(0, true);
    CHECK(tia.read(INPT4) == 0x00);
    tia.setFireButton(0, false);
    CHECK(tia.read(INPT4) == 0x80);

    // Latched mode (VBLANK bit 6): a press stays until the latch is re-armed.
    tia.write(VBLANK, 0x40); // VBLANK takes effect one clock late
    tia.tick();
    tia.tick();
    tia.setFireButton(1, true);
    tia.setFireButton(1, false);
    CHECK(tia.read(INPT4 + 1) == 0x00);
    tia.write(VBLANK, 0x00);
    tia.tick();
    tia.tick();
    CHECK(tia.read(INPT4 + 1) == 0x80);

    // Paddle: dumped to ground while VBLANK bit 7 is set, charges once released.
    CHECK(tia.read(INPT0) == 0x00); // nothing connected: never charges
    tia.setPaddleChargeTime(0, 100);
    tia.write(VBLANK, 0x80);
    tia.tick();
    CHECK(tia.read(INPT0) == 0x00);
    tia.write(VBLANK, 0x00);
    tia.tick();
    for (int i = 0; i < 98; ++i)
        tia.tick();
    CHECK(tia.read(INPT0) == 0x00);
    tia.tick();
    tia.tick();
    CHECK(tia.read(INPT0) == 0x80);
}

TEST_CASE("TIA: state round trip", "[tia]")
{
    Bench a;
    a.tia.write(PF1, 0x55);
    a.at(kLine, 68 + 33);
    a.tia.write(RESP0, 0);
    a.tia.write(GRP0, 0xA5);
    a.tia.write(HMP0, 0x30);
    a.tia.write(HMOVE, 0); // leaves the delay queue non-empty
    a.clocks(2);

    emu::StateWriter w;
    Tia::serialize(a.tia, w);
    Tia copy;
    emu::StateReader r(w.data());
    Tia::serialize(copy, r);

    for (int i = 0; i < 5 * Tia::kClocksPerLine; ++i) {
        a.tia.tick();
        copy.tick();
    }
    CHECK(copy.player(0).counter == a.tia.player(0).counter);
    const auto fa = a.tia.picture(), fb = copy.picture();
    bool same = true;
    for (int y = 0; y < Tia::kHeight; ++y)
        for (int x = 0; x < Tia::kWidth; ++x)
            same = same && fa.row(y)[x] == fb.row(y)[x];
    CHECK(same);
}

TEST_CASE("TIA: blending frames steadies objects drawn on alternate frames", "[tia]")
{
    constexpr std::uint8_t kWhite = 0x0E;
    Bench b;
    // A frame: VSYNC (ends the previous one), then the background in `bg` down past kLine.
    const auto frame = [&](std::uint8_t bg) {
        b.tia.write(VSYNC, 0x02);
        b.clocks(3 * Tia::kClocksPerLine);
        b.tia.write(VSYNC, 0);
        b.tia.write(COLUBK, bg);
        b.finishLine(b.tia.topLine() + kLine);
    };
    const auto pixel = [&](const Tia& tia, int frames) { return tia.picture(frames).row(kLine)[80]; };

    for (int i = 0; i < 4; ++i)
        frame(i % 2 ? kBg : kWhite);
    // Shown as drawn, the background alternates; blended, it is a steady grey.
    CHECK(pixel(b.tia, 1) == Tia::colour(kBg));
    const auto grey = pixel(b.tia, 2);
    const auto level = grey & 0xFF;
    CHECK(((grey >> 8) & 0xFF) == level);
    CHECK(((grey >> 16) & 0xFF) == level);
    // Averaged in linear light: half of 0xEC's light is ~0xAD, much brighter than 0xEC / 2.
    CHECK(level >= 0xA8);
    CHECK(level <= 0xB2);
    CHECK(pixel(b.tia, 4) == grey);

    frame(kWhite);
    CHECK(pixel(b.tia, 1) == Tia::colour(kWhite));
    CHECK(pixel(b.tia, 2) == grey);
    CHECK(pixel(b.tia, 4) == grey);
    // Pixels that are the same in every frame keep their exact colour (here the rows below
    // kLine, never drawn, are pure black).
    CHECK(b.tia.picture(4).row(kLine + 10)[80] == 0xFF000000u);

    // The previous frames are part of the state.
    emu::StateWriter w;
    Tia::serialize(b.tia, w);
    Tia copy;
    emu::StateReader r(w.data());
    Tia::serialize(copy, r);
    CHECK(pixel(copy, 4) == grey);
}

TEST_CASE("TIA: flicker reduction keeps objects at full colour without trails", "[tia]")
{
    Bench b;
    const int top = b.tia.topLine() + kLine;
    // A frame with P0 (8 pixels wide, 4 lines tall) reset at hctr `at`, or without it.
    const auto frame = [&](int at) {
        b.tia.write(VSYNC, 0x02);
        b.clocks(3 * Tia::kClocksPerLine);
        b.tia.write(VSYNC, 0);
        b.tia.write(GRP0, 0);
        if (at >= 0) {
            b.at(top - 1, at);
            b.tia.write(RESP0, 0);
            b.at(top, 0);
            b.tia.write(GRP0, 0xFF);
        }
        b.finishLine(top + 3);
        b.tia.write(GRP0, 0);
        b.finishLine(top + 6);
    };
    // The P0-coloured pixels of the test row, as columns.
    const auto player = [&](int frames) {
        const auto picture = b.tia.picture(frames);
        std::vector<int> xs;
        for (int x = 0; x < Tia::kWidth; ++x)
            if (picture.row(kLine)[x] == Tia::colour(kP0))
                xs.push_back(x);
        return xs;
    };

    SECTION("an object moving every frame leaves no trail")
    {
        for (int f = 0; f < 6; ++f)
            frame(100 + f);
        CHECK(player(1).size() == 8);
        CHECK(player(4) == player(1));
        CHECK(player(2) == player(1));
    }
    SECTION("an object drawn on alternate frames stays lit")
    {
        for (int f = 0; f < 6; ++f)
            frame(f % 2 ? -1 : 100);
        CHECK(player(1).empty());
        CHECK(player(2).size() == 8);
        CHECK(player(4).size() == 8);
    }
    SECTION("an object drawn on alternate frames and moving shows once, where it was last drawn")
    {
        for (int f = 0; f < 6; ++f)
            frame(f % 2 ? -1 : 100 + 3 * f);
        const auto latest = [&] {
            frame(100 + 3 * 6);
            return player(1);
        }();
        frame(-1);
        CHECK(player(4) == latest);
        CHECK(player(2) == latest);
    }
    SECTION("an object drawn every 4th frame stays lit with 4 frames, not with 2")
    {
        for (int f = 0; f < 8; ++f) // drawn in frames 0 and 4; frame 7 is the latest
            frame(f % 4 ? -1 : 100);
        CHECK(player(4).size() == 8);
        CHECK(player(2).empty());
    }
}
