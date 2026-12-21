#pragma once

#include "Settings.h"

#include "emu/Input.h"

#include <SDL3/SDL.h>

#include <optional>
#include <string>
#include <vector>

namespace frontend {

// Turns keyboard and gamepad state into emu::InputState, using bindings derived from the
// running system's InputLayout. Port 0 = keyboard + first gamepad, port N = gamepad N+1.
// Analogue axes (InputLayout::axes, e.g. paddle knobs): port 0's first axis follows horizontal
// mouse movement over the game picture. Systems may also turn them with their digital buttons.
class InputMapper {
public:
    struct Binding {
        SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
        SDL_GamepadButton padButton = SDL_GAMEPAD_BUTTON_INVALID;
        SDL_GamepadAxis padAxis = SDL_GAMEPAD_AXIS_INVALID; // left stick for directions
        int axisDirection = 0;                              // -1 or +1
    };

    ~InputMapper();

    void setLayout(const emu::InputLayout& layout);
    const emu::InputLayout& layout() const { return layout_; }
    const std::vector<Binding>& bindings() const { return bindings_; }

    void setBinding(std::size_t button, const Binding& binding);
    void resetToDefaults();

    // Bindings are stored per system: input.<system>.<button>.key / .pad / .axis
    void load(const Settings& settings, const std::string& systemId);
    void save(Settings& settings, const std::string& systemId) const;

    // Remapping: the next key press (Keyboard) or gamepad button / stick movement (Gamepad)
    // becomes the binding of `button`. Escape cancels.
    enum class CaptureDevice { Keyboard, Gamepad };
    void beginCapture(std::size_t button, CaptureDevice device);
    void cancelCapture() { capture_.reset(); }
    bool capturing(std::size_t button, CaptureDevice device) const
    {
        return capture_ && capture_->button == button && capture_->device == device;
    }
    bool capturing() const { return capture_.has_value(); }
    // Returns true if the event was consumed by a capture in progress; `changed` is set when a
    // binding was assigned.
    bool handleCapture(const SDL_Event& event, bool& changed);

    void handleEvent(const SDL_Event& event); // gamepad hot-plug

    // keyboardEnabled is false while the UI is using the keyboard.
    emu::InputState poll(int port, bool keyboardEnabled) const;

    std::size_t gamepadCount() const { return gamepads_.size(); }

    // Horizontal mouse movement over the game, in window pixels (only used with axes).
    void addMouseMotion(float dx);
    // Axis units (of 65536) per pixel of mouse movement.
    int mouseSensitivity() const { return mouseSensitivity_; }
    void setMouseSensitivity(int unitsPerPixel);
    static constexpr int kMinMouseSensitivity = 32;
    static constexpr int kMaxMouseSensitivity = 2048;

    static std::string describe(const Binding& binding);
    static std::string describeKey(const Binding& binding);
    static std::string describePad(const Binding& binding);

private:
    emu::InputLayout layout_;
    std::vector<Binding> bindings_;
    std::vector<SDL_Gamepad*> gamepads_;
    float mouseAxis_ = 0.0f;
    int mouseSensitivity_ = 256;

    struct Capture {
        std::size_t button;
        CaptureDevice device;
    };
    std::optional<Capture> capture_;
};

} // namespace frontend
