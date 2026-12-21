#pragma once

// The Atari 2600's TIA (Television Interface Adaptor), video part: the playfield, two players,
// two missiles and the ball, drawn one colour clock at a time, plus the collision latches and
// the input ports. The audio half lives in TiaAudio.
//
// Timing (one call to tick() = one colour clock; three per CPU cycle):
// - A line is 228 colour clocks: 68 of horizontal blank, then 160 visible pixels. HMOVE
//   extends the blank by 8 clocks (the black "comb" at the left edge).
// - Each object has a position counter (0-159) that only advances on visible pixels. RESPx /
//   RESMx / RESBL load it with 157 (159 in HBLANK, 158 late in an extended HBLANK); when it
//   reaches a start value (156 for the main copy, +16 / +32 / +64 for NUSIZ copies) the
//   object starts drawing 5 (players) or 4 (missiles, ball) clocks later.
// - HMOVE takes effect 6 clocks after the write. A 4-bit counter then runs from 15 down, one
//   step every 4 clocks; every object gets an extra position clock per step during HBLANK
//   until the step matches its HMxx value (bits 7-4, bit 7 inverted): moves of -8...+7.
// - Some writes reach the hardware a few clocks late (PF 2, GRP 1, ENAxx 1, HMxx 2, REFP 1,
//   VBLANK 1); they wait in a small delay queue.
// The model follows Andrew Towers' "TIA Hardware Notes" and the constants Stella uses. Not
// modelled: the "starfield" effect of HMxx writes during HMOVE, NUSIZ changes in the middle of
// drawing a copy, and the inverted movement clock phase quirks.
//
// Frames: line numbers restart when VSYNC ends. A fixed window of kHeight lines starting
// topLine() lines after VSYNC is shown (NTSC games draw lines ~37-228, PAL ones ~45-272); a frame is complete when VSYNC starts again (or after
// kMaxLines lines without one, so that programs that never sync still show something).

#include "emu/Video.h"

#include "emu/State.h"

#include <array>
#include <cstdint>
#include <type_traits>

namespace emu::systems::atari2600 {

class Tia {
public:
    static constexpr int kClocksPerLine = 228;
    static constexpr int kHBlank = 68;
    static constexpr int kWidth = 160;
    static constexpr int kHeight = 240;   // lines shown
    static constexpr int kTopLine = 22;   // default (NTSC) first line shown, counted from VSYNC
    static constexpr int kTopLinePal = 37;
    static constexpr int kMaxLines = 320; // a frame without VSYNC ends here

    Tia();
    void reset();

    // --- CPU side -----------------------------------------------------------------------
    // Register write (A5-A0); audio registers ($15-$1A) are handled by TiaAudio.
    void write(std::uint8_t address, std::uint8_t value);
    // Register read (A3-A0): only bits 7 and 6 are driven.
    std::uint8_t read(std::uint8_t address);
    std::uint8_t peek(std::uint8_t address) const;
    // WSYNC: the CPU must wait (RDY low) until the line ends.
    bool rdyLow() const { return wsync_; }

    // --- clock --------------------------------------------------------------------------
    void tick();
    int hcounter() const { return hctr_; }
    int frameLine() const { return frameLine_; }
    std::uint64_t clock() const { return clock_; }
    // Set when a frame has been completed; the system clears it.
    bool frameDone() const { return frameDone_; }
    void clearFrameDone() { frameDone_ = false; }
    // Lines from one VSYNC start to the next (262 on NTSC, 312 on PAL).
    int linesInLastFrame() const { return lastFrameLines_; }

    // --- inputs ---------------------------------------------------------------------------
    void setFireButton(int port, bool pressed); // INPT4 / INPT5
    // Paddle potentiometer as the time (in colour clocks) the capacitor on INPT0-3 takes to
    // charge after VBLANK bit 7 stops dumping it; negative = nothing connected (never charges).
    void setPaddleChargeTime(int paddle, std::int64_t clocks) { paddleCharge_[static_cast<std::size_t>(paddle)] = clocks; }
    std::int64_t paddleChargeTime(int paddle) const { return paddleCharge_[static_cast<std::size_t>(paddle)]; }

    // The frame being drawn (complete once frameDone() is set). With blendFrames > 1, flicker
    // reduction over that many frames (this one and the previous ones): games that draw some
    // objects only on every 2nd or 4th frame (Pac-Man's ghosts, Asteroids) show them steadily,
    // as a CRT's afterglow did. A movable object's pixels stay lit until that object is drawn
    // again near them (so objects that move each frame leave no trail); the playfield and
    // background are averaged in linear light.
    FrameView picture(int blendFrames = 1) const;
    static constexpr int kMaxBlendFrames = 4;
    void setTopLine(int line) { topLine_ = line; }
    int topLine() const { return topLine_; }

    // --- inspection (debugger) ----------------------------------------------------------
    struct ObjectInfo {
        int counter;     // position counter (0-159)
        bool drawing;    // a copy is being drawn
        std::uint8_t hm; // HMxx value
    };
    ObjectInfo player(int i) const;
    ObjectInfo missile(int i) const;
    ObjectInfo ball() const;
    // Value last written to each write register (A5-A0), for the debugger.
    const std::array<std::uint8_t, 64>& writeRegisters() const { return regs_; }
    std::uint16_t collisions() const { return collisions_; }
    bool vblank() const { return vblank_ & 0x02; }
    bool vsync() const { return vsync_; }
    // RGB for a COLUxx value with the NTSC or PAL palette.
    static Pixel colour(std::uint8_t colu, bool pal = false);
    void setPal(bool pal) { pal_ = pal; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("tia");
        ar.io(self.regs_);
        ar.io(self.hctr_);
        ar.io(self.clock_);
        ar.io(self.hblank_);
        ar.io(self.extendedHblank_);
        ar.io(self.wsync_);
        ar.io(self.vsync_);
        ar.io(self.vblank_);
        ar.io(self.frameLine_);
        ar.io(self.frameDone_);
        ar.io(self.lastFrameLines_);
        ar.io(self.frameLines_);
        ar.io(self.movementInProgress_);
        ar.io(self.movementClock_);
        for (auto* p : {&self.p0_, &self.p1_})
            serializePlayer(*p, ar);
        for (auto* m : {&self.m0_, &self.m1_})
            serializeMissile(*m, ar);
        serializeBall(self.ball_, ar);
        ar.io(self.pf0_);
        ar.io(self.pf1_);
        ar.io(self.pf2_);
        ar.io(self.ctrlpf_);
        ar.io(self.pfReflectLatched_);
        ar.io(self.pfOn_);
        ar.io(self.colup0_);
        ar.io(self.colup1_);
        ar.io(self.colupf_);
        ar.io(self.colubk_);
        ar.io(self.collisions_);
        ar.io(self.fireLatched_);
        ar.io(self.fire_);
        ar.io(self.dumpReleased_);
        ar.io(self.paddleCharge_);
        ar.io(self.queueCount_);
        for (auto& e : self.queue_) {
            ar.io(e.address);
            ar.io(e.value);
            ar.io(e.remaining);
        }
        ar.io(self.frame_);
        ar.io(self.objects_);
        ar.io(self.history_);
        ar.io(self.objectHistory_);
        ar.io(self.historyPos_);
        if constexpr (!std::is_const_v<Self>)
            if (self.historyPos_ >= self.history_.size())
                throw StateError("TIA: bad frame history position");
    }

private:
    // Shared by the five objects.
    struct Object {
        std::uint8_t counter = 0;   // position counter, 0-159
        std::uint8_t hmClocks = 8;  // movement steps after which HMOVE stops moving it
        bool moving = false;
        bool rendering = false;
        std::int8_t renderCounter = 0;
    };
    struct Player : Object {
        std::uint8_t nusiz = 0;
        std::uint8_t divider = 1;   // 1, 2 or 4 (NUSIZ 5 / 7: double / quad width)
        std::uint8_t sample = 0;    // pattern bit being drawn
        std::uint8_t copy = 0;      // 1 = main copy
        std::uint8_t grpNew = 0, grpOld = 0;
        bool reflect = false, vdel = false;
        bool on = false;            // drawing a pixel this clock
    };
    struct Missile : Object {
        std::uint8_t nusiz = 0;
        std::uint8_t width = 1;
        bool enabled = false, resmp = false;
        bool on = false;
    };
    struct Ball : Object {
        std::uint8_t width = 1;
        bool enabledNew = false, enabledOld = false, vdel = false;
        bool on = false;
    };
    struct Pending {
        std::uint8_t address = 0, value = 0, remaining = 0;
    };

    template <class O, class Archive>
    static void serializeObject(O& o, Archive& ar)
    {
        ar.io(o.counter);
        ar.io(o.hmClocks);
        ar.io(o.moving);
        ar.io(o.rendering);
        ar.io(o.renderCounter);
    }
    template <class P, class Archive>
    static void serializePlayer(P& p, Archive& ar)
    {
        serializeObject(p, ar);
        ar.io(p.nusiz);
        ar.io(p.divider);
        ar.io(p.sample);
        ar.io(p.copy);
        ar.io(p.grpNew);
        ar.io(p.grpOld);
        ar.io(p.reflect);
        ar.io(p.vdel);
        ar.io(p.on);
    }
    template <class M, class Archive>
    static void serializeMissile(M& m, Archive& ar)
    {
        serializeObject(m, ar);
        ar.io(m.nusiz);
        ar.io(m.width);
        ar.io(m.enabled);
        ar.io(m.resmp);
        ar.io(m.on);
    }
    template <class B, class Archive>
    static void serializeBall(B& b, Archive& ar)
    {
        serializeObject(b, ar);
        ar.io(b.width);
        ar.io(b.enabledNew);
        ar.io(b.enabledOld);
        ar.io(b.vdel);
        ar.io(b.on);
    }

    void apply(std::uint8_t address, std::uint8_t value); // a write reaching the hardware
    void push(std::uint8_t address, std::uint8_t value, std::uint8_t delay);
    void runQueue();
    void tickMovement();
    void tickPlayer(Player& p);
    void tickMissile(Missile& m, const Player& owner);
    void tickBall(Ball& b);
    void tickPlayfield(int x);
    std::uint8_t resetCounter() const;
    void resetPlayer(Player& p);
    void resetMissile(Missile& m);
    void resetBall(Ball& b);
    void setNusizPlayer(Player& p, std::uint8_t value);
    void renderPixel(int x, bool comb);
    void nextLine();
    void startFrame();
    bool inputBit(int index) const;

    std::array<std::uint8_t, 64> regs_{};
    int hctr_ = 0;
    std::uint64_t clock_ = 0;
    bool hblank_ = true;
    bool extendedHblank_ = false;
    bool wsync_ = false;
    bool vsync_ = false;
    std::uint8_t vblank_ = 0;
    int frameLine_ = 0;
    bool frameDone_ = false;
    int lastFrameLines_ = 262;
    int frameLines_ = 0; // lines since VSYNC started
    int topLine_ = kTopLine;
    bool pal_ = false;

    bool movementInProgress_ = false;
    int movementClock_ = 0;

    Player p0_, p1_;
    Missile m0_, m1_;
    Ball ball_;

    std::uint8_t pf0_ = 0, pf1_ = 0, pf2_ = 0, ctrlpf_ = 0;
    bool pfReflectLatched_ = false;
    bool pfOn_ = false;
    std::uint8_t colup0_ = 0, colup1_ = 0, colupf_ = 0, colubk_ = 0;

    // Collision latches, one bit per pair (see Tia.cpp).
    std::uint16_t collisions_ = 0;

    std::array<bool, 2> fireLatched_{false, false}; // VBLANK bit 6 latches (true = was pressed)
    std::array<bool, 2> fire_{false, false};
    std::uint64_t dumpReleased_ = 0; // clock at which VBLANK bit 7 last stopped dumping
    std::array<std::int64_t, 4> paddleCharge_{-1, -1, -1, -1};

    std::array<Pending, 16> queue_{};
    std::uint8_t queueCount_ = 0;

    // The picture as palette entries (COLUxx >> 1), or kBlank for pure black (HBLANK comb,
    // VBLANK). The previous frames are kept for blending.
    static constexpr std::uint8_t kBlank = 0x80;
    using IndexFrame = std::array<std::uint8_t, kWidth * kHeight>;
    IndexFrame frame_{};
    // Per pixel, the movable objects its colour came from (kObjP0 | ...; 0 = playfield or
    // background).
    static constexpr std::uint8_t kObjP0 = 1, kObjP1 = 2, kObjM0 = 4, kObjM1 = 8, kObjBL = 16;
    IndexFrame objects_{};
    std::array<IndexFrame, kMaxBlendFrames - 1> history_{}; // [historyPos_] = the previous frame
    std::array<IndexFrame, kMaxBlendFrames - 1> objectHistory_{};
    std::uint8_t historyPos_ = 0;
    mutable std::array<Pixel, kWidth * kHeight> rgb_{};
};

} // namespace emu::systems::atari2600
