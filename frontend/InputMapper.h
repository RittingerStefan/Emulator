#pragma once

#include "emu/Input.h"

#include <SDL3/SDL.h>

#include <string>
#include <vector>

namespace frontend {

// Turns keyboard and gamepad state into emu::InputState, using bindings derived from the
// running system's InputLayout. Port 0 = keyboard + first gamepad, port N = gamepad N+1.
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

    void handleEvent(const SDL_Event& event); // gamepad hot-plug

    // keyboardEnabled is false while the UI is using the keyboard.
    emu::InputState poll(int port, bool keyboardEnabled) const;

    std::size_t gamepadCount() const { return gamepads_.size(); }

    static std::string describe(const Binding& binding);

private:
    emu::InputLayout layout_;
    std::vector<Binding> bindings_;
    std::vector<SDL_Gamepad*> gamepads_;
};

} // namespace frontend
