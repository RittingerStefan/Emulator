#pragma once

#include "emu/Audio.h"
#include "emu/Input.h"
#include "emu/State.h"
#include "emu/Video.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace emu {

// Runtime description of a running system. May change after loadRom()
// (e.g. a PAL cartridge switches fps), so the frontend re-reads it after loading.
struct SystemInfo {
    std::string id;                  // matches SystemDescriptor::id
    VideoSpec video;
    AudioSpec audio;
    InputLayout input;
    std::uint32_t stateVersion = 1;  // bump when the save-state layout changes
};

struct LoadOptions {
    std::string romName; // file name without directory, for logging / heuristics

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
};

} // namespace emu
