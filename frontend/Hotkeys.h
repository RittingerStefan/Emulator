#pragma once

#include "Settings.h"

#include <SDL3/SDL.h>

#include <array>
#include <optional>
#include <string>

namespace frontend {

// Frontend actions bound to keyboard shortcuts (remappable in Settings > Controls).
enum class Action : int {
    OpenRom,
    Library,
    Pause,
    FrameAdvance,
    FrameBack,
    Rewind,      // held
    FastForward, // held
    ToggleFastForward,
    Reset,
    PowerCycle,
    SaveState,
    LoadState,
    NextSlot,
    PreviousSlot,
    Screenshot,
    Fullscreen,
    Debugger,
    Count
};

struct KeyChord {
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool operator==(const KeyChord&) const = default;
};

class Hotkeys {
public:
    static constexpr int kCount = static_cast<int>(Action::Count);

    Hotkeys();

    static const char* name(Action action);
    static bool isHeld(Action action); // acts while the key is down (rewind, fast-forward)

    const KeyChord& binding(Action action) const { return bindings_[static_cast<std::size_t>(action)]; }
    void setBinding(Action action, KeyChord chord) { bindings_[static_cast<std::size_t>(action)] = chord; }
    void resetToDefaults();

    // The action a key press triggers, if any (held actions are not reported here).
    std::optional<Action> match(const SDL_KeyboardEvent& key) const;
    // For held actions: is the bound key down right now (modifiers ignored)?
    bool held(Action action) const;

    void load(const Settings& settings);
    void save(Settings& settings) const;

    static std::string describe(const KeyChord& chord);
    static KeyChord parse(const std::string& text);
    static KeyChord chordFromEvent(const SDL_KeyboardEvent& key);

private:
    std::array<KeyChord, kCount> bindings_{};
};

} // namespace frontend
