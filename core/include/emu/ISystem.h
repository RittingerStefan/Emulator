#pragma once

#include "emu/Audio.h"
#include "emu/Debug.h"
#include "emu/Input.h"
#include "emu/State.h"
#include "emu/Video.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace emu {

// A user-selectable setting with a fixed list of choices, e.g. a compatibility profile or the
// CPU speed. The frontend lists these generically; it does not know what they mean.
struct SystemOption {
    std::string id;                   // stable key, e.g. "profile"
    std::string name;                 // label shown in the UI
    std::string description;          // tooltip
    std::vector<std::string> choices; // labels of the choices
    int defaultChoice = 0;
};

// Runtime description of a running system. May change after loadRom()
// (e.g. a PAL cartridge switches fps), so the frontend re-reads it after loading.
struct SystemInfo {
    std::string id;                  // matches SystemDescriptor::id
    VideoSpec video;
    AudioSpec audio;
    InputLayout input;
    std::vector<SystemOption> options;
    std::uint32_t stateVersion = 1;  // bump when the save-state layout changes
};

struct LoadOptions {
    std::string romName; // file name without directory, for logging / heuristics

    // Seed for everything that is random on real hardware (RNG instructions, power-on RAM).
    // The frontend passes a fresh value; tests and the headless runner keep it fixed so runs
    // are reproducible. Given the same seed, a system must behave identically.
    std::uint64_t entropySeed = 0;

    // Lets a system ask for an auxiliary file (BIOS, boot ROM) by name. The frontend decides
    // where to look. Returns nullopt when the file is not available.
    std::function<std::optional<std::vector<std::uint8_t>>(std::string_view name)> loadAuxFile;
};

struct LoadResult {
    bool ok = true;
    std::string error;

    static LoadResult success() { return {}; }
    static LoadResult failure(std::string message) { return {false, std::move(message)}; }
    explicit operator bool() const { return ok; }
};

// The contract every emulated platform implements. The frontend, the headless runner and the
// tests use nothing else, which is what lets new systems be added without touching them.
//
// Threading: all calls come from a single thread.
class ISystem {
public:
    virtual ~ISystem() = default;

    virtual const SystemInfo& info() const = 0;

    // Called once, before anything else. `rom` may be empty if the descriptor sets romOptional.
    virtual LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) = 0;

    // hard = power cycle (clears RAM), soft = reset button.
    virtual void reset(bool hard) = 0;

    // Emulates exactly one video frame using the input last passed to setInput().
    virtual void runFrame() = 0;

    virtual void setInput(int port, const InputState& state) = 0;

    // The most recent completed frame.
    virtual FrameView frame() const = 0;

    // Moves up to out.size() samples produced so far into `out`; returns the sample count.
    virtual std::size_t readAudio(std::span<std::int16_t> out) = 0;

    // Serialises the complete emulation state (not the ROM). Must be deterministic:
    // load(save()) followed by N frames has to match running N frames directly.
    virtual void saveState(StateWriter& out) const = 0;
    virtual void loadState(StateReader& in) = 0;

    // Battery-backed cartridge RAM, persisted by the frontend as a .sav file. Empty if none.
    virtual std::span<std::uint8_t> batteryRam() { return {}; }

    // Options declared in info().options. Values are choice indices. Settings that change
    // emulation behaviour belong in the save state, so loading a state may change them.
    virtual int getOption(std::string_view /*id*/) const { return -1; }
    virtual void setOption(std::string_view /*id*/, int /*choice*/) {}

    // Debugging support (see emu/Debug.h), or nullptr. Owned by the system. With breakpoints
    // set, runFrame() may return before the frame is complete; debugger()->control()
    // .takeBreak() then says why, and the next runFrame() continues where it stopped.
    virtual IDebugger* debugger() { return nullptr; }
};

} // namespace emu
