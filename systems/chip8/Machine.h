#pragma once

// CHIP-8 interpreter core: memory, registers, timers, display and instruction execution.
// Knows nothing about frames, audio output or the frontend - see Chip8System for that.
//
// References: Cowgod's CHIP-8 technical reference, Laurence Scotford's COSMAC VIP articles,
// Tobias V. Langhoff's "Guide to making a CHIP-8 emulator", Timendus' CHIP-8 test suite.

#include "emu/Debug.h"

#include <array>
#include <cstdint>
#include <span>

namespace emu::systems::chip8 {

// Behaviour that differs between CHIP-8 interpreters ("quirks"). Games are written for one
// set of quirks, so the wrong set makes some games misbehave.
struct Quirks {
    bool vfReset = true;         // 8XY1/8XY2/8XY3 reset VF to 0
    bool memoryIncrement = true; // FX55/FX65 leave I pointing past the last register
    bool displayWait = true;     // DXYN waits for the vertical blank (max. one sprite per frame)
    bool clipping = true;        // sprites are clipped at the screen edge instead of wrapping
    bool shiftVx = false;        // 8XY6/8XYE shift VX in place instead of VY
    bool jumpVx = false;         // BNNN behaves as BXNN: jump to XNN + VX instead of NNN + V0

    // The original interpreter on the RCA COSMAC VIP (1977).
    static constexpr Quirks cosmacVip() { return {}; }

    // What most programs written since the 1990s expect (CHIP-48 / SUPER-CHIP behaviour).
    static constexpr Quirks modern() { return {false, false, false, true, true, true}; }

    bool operator==(const Quirks&) const = default;
};

class Machine {
public:
    static constexpr int kWidth = 64;
    static constexpr int kHeight = 32;
    static constexpr std::size_t kMemorySize = 4096;
    static constexpr std::uint16_t kProgramStart = 0x200;
    static constexpr std::uint16_t kFontStart = 0x050;
    static constexpr std::size_t kMaxProgramSize = kMemorySize - kProgramStart;

    enum class StepResult {
        Continue,
        EndFrame, // display-wait quirk: a sprite was drawn, nothing more happens this frame
    };

    // Clears the machine, installs the font and copies the program to 0x200.
    // Returns false if the program does not fit in memory.
    bool reset(std::span<const std::uint8_t> program, std::uint64_t seed);

    // Executes one instruction (or one polling step while FX0A waits for a key).
    StepResult step();

    // Called at 60 Hz.
    void tickTimers();

    // Bit k set = hex key k is held.
    void setKeys(std::uint16_t keys) { keys_ = keys; }

    bool soundActive() const { return soundTimer > 0; }
    bool waitingForKey() const { return waitingForKey_; } // FX0A in progress: step() only polls the keys

    // Set by the system to report memory accesses for watchpoints (not part of the state).
    DebugControl* debug = nullptr;
    bool pixel(int x, int y) const { return display[static_cast<std::size_t>(y * kWidth + x)] != 0; }

    // --- state (public so the system wrapper, tests and a future debugger can inspect it) ---
    Quirks quirks;
    std::array<std::uint8_t, kMemorySize> memory{};
    std::array<std::uint8_t, 16> v{};
    std::uint16_t i = 0;
    std::uint16_t pc = kProgramStart;
    std::uint8_t sp = 0;
    std::array<std::uint16_t, 16> stack{};
    std::uint8_t delayTimer = 0;
    std::uint8_t soundTimer = 0;
    std::array<std::uint8_t, kWidth * kHeight> display{};

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("chip8.machine");
        ar.io(self.quirks.vfReset);
        ar.io(self.quirks.memoryIncrement);
        ar.io(self.quirks.displayWait);
        ar.io(self.quirks.clipping);
        ar.io(self.quirks.shiftVx);
        ar.io(self.quirks.jumpVx);
        ar.io(self.memory);
        ar.io(self.v);
        ar.io(self.i);
        ar.io(self.pc);
        ar.io(self.sp);
        ar.io(self.stack);
        ar.io(self.delayTimer);
        ar.io(self.soundTimer);
        ar.io(self.display);
        ar.io(self.keys_);
        ar.io(self.waitingForKey_);
        ar.io(self.waitRegister_);
        ar.io(self.waitKey_);
        ar.io(self.rng_);
    }

private:
    std::uint8_t read(std::uint32_t address) const
    {
        address &= kMemorySize - 1;
        if (debug && debug->watchingMemory())
            debug->memoryAccess(address, false);
        return memory[address];
    }
    void write(std::uint32_t address, std::uint8_t value)
    {
        address &= kMemorySize - 1;
        if (debug && debug->watchingMemory())
            debug->memoryAccess(address, true);
        memory[address] = value;
    }
    bool keyDown(std::uint8_t key) const { return (keys_ >> (key & 0xF)) & 1u; }
    std::uint8_t random();

    void draw(std::uint8_t x, std::uint8_t y, std::uint8_t rows);
    void stepKeyWait();

    std::uint16_t keys_ = 0;
    bool waitingForKey_ = false; // FX0A in progress
    std::uint8_t waitRegister_ = 0;
    std::int8_t waitKey_ = -1;   // key pressed during FX0A, awaiting release
    std::uint32_t rng_ = 1;
};

} // namespace emu::systems::chip8
