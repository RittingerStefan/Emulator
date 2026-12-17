#include "Hotkeys.h"

namespace frontend {

namespace {

struct ActionInfo {
    const char* id;   // settings key
    const char* name; // UI label
    KeyChord defaults;
    bool held;
};

constexpr KeyChord key(SDL_Scancode k, bool ctrl = false, bool shift = false) { return {k, ctrl, shift, false}; }

const std::array<ActionInfo, Hotkeys::kCount> kActions = {{
    {"open_rom", "Open ROM", key(SDL_SCANCODE_O, true), false},
    {"library", "ROM library", key(SDL_SCANCODE_L, true), false},
    {"pause", "Pause / resume", key(SDL_SCANCODE_ESCAPE), false},
    {"frame_advance", "Frame advance (while paused)", key(SDL_SCANCODE_BACKSLASH), false},
    {"frame_back", "Frame back (while paused)", key(SDL_SCANCODE_BACKSLASH, false, true), false},
    {"rewind", "Rewind (hold)", key(SDL_SCANCODE_BACKSPACE), true},
    {"fast_forward", "Fast-forward (hold)", key(SDL_SCANCODE_TAB), true},
    {"toggle_fast_forward", "Fast-forward (toggle)", key(SDL_SCANCODE_TAB, false, true), false},
    {"reset", "Reset", key(SDL_SCANCODE_F3), false},
    {"power_cycle", "Power cycle", key(SDL_SCANCODE_F3, false, true), false},
    {"save_state", "Save state", key(SDL_SCANCODE_F5), false},
    {"load_state", "Load state", key(SDL_SCANCODE_F7), false},
    {"next_slot", "Next state slot", key(SDL_SCANCODE_F6), false},
    {"previous_slot", "Previous state slot", key(SDL_SCANCODE_F6, false, true), false},
    {"screenshot", "Screenshot", key(SDL_SCANCODE_F12), false},
    {"fullscreen", "Fullscreen", key(SDL_SCANCODE_F11), false},
    {"debugger", "Debugger", key(SDL_SCANCODE_D, true), false},
}};

const ActionInfo& info(Action a) { return kActions[static_cast<std::size_t>(a)]; }

} // namespace

Hotkeys::Hotkeys() { resetToDefaults(); }

const char* Hotkeys::name(Action action) { return info(action).name; }
bool Hotkeys::isHeld(Action action) { return info(action).held; }

void Hotkeys::resetToDefaults()
{
    for (int i = 0; i < kCount; ++i)
        bindings_[static_cast<std::size_t>(i)] = kActions[static_cast<std::size_t>(i)].defaults;
}

KeyChord Hotkeys::chordFromEvent(const SDL_KeyboardEvent& key)
{
    return {key.scancode, (key.mod & SDL_KMOD_CTRL) != 0, (key.mod & SDL_KMOD_SHIFT) != 0, (key.mod & SDL_KMOD_ALT) != 0};
}

std::optional<Action> Hotkeys::match(const SDL_KeyboardEvent& key) const
{
    const KeyChord pressed = chordFromEvent(key);
    for (int i = 0; i < kCount; ++i) {
        const auto a = static_cast<Action>(i);
        if (!isHeld(a) && bindings_[static_cast<std::size_t>(i)].key != SDL_SCANCODE_UNKNOWN &&
            bindings_[static_cast<std::size_t>(i)] == pressed)
            return a;
    }
    return std::nullopt;
}

bool Hotkeys::held(Action action) const
{
    const KeyChord& chord = binding(action);
    if (chord.key == SDL_SCANCODE_UNKNOWN)
        return false;
    return SDL_GetKeyboardState(nullptr)[chord.key];
}

std::string Hotkeys::describe(const KeyChord& chord)
{
    if (chord.key == SDL_SCANCODE_UNKNOWN)
        return "(unbound)";
    std::string text;
    if (chord.ctrl)
        text += "Ctrl+";
    if (chord.alt)
        text += "Alt+";
    if (chord.shift)
        text += "Shift+";
    return text + SDL_GetScancodeName(chord.key);
}

KeyChord Hotkeys::parse(const std::string& text)
{
    KeyChord chord;
    std::string rest = text;
    for (;;) {
        if (rest.starts_with("Ctrl+") && rest.size() > 5) {
            chord.ctrl = true;
            rest = rest.substr(5);
        } else if (rest.starts_with("Alt+") && rest.size() > 4) {
            chord.alt = true;
            rest = rest.substr(4);
        } else if (rest.starts_with("Shift+") && rest.size() > 6) {
            chord.shift = true;
            rest = rest.substr(6);
        } else {
            break;
        }
    }
    chord.key = rest == "(unbound)" ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(rest.c_str());
    return chord;
}

void Hotkeys::load(const Settings& settings)
{
    resetToDefaults();
    for (int i = 0; i < kCount; ++i) {
        const std::string value = settings.getString(std::string("hotkey.") + kActions[static_cast<std::size_t>(i)].id);
        if (!value.empty())
            bindings_[static_cast<std::size_t>(i)] = parse(value);
    }
}

void Hotkeys::save(Settings& settings) const
{
    for (int i = 0; i < kCount; ++i)
        settings.setString(std::string("hotkey.") + kActions[static_cast<std::size_t>(i)].id,
                     describe(bindings_[static_cast<std::size_t>(i)]));
}

} // namespace frontend
