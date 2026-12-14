#include "InputMapper.h"

#include <algorithm>

namespace frontend {

namespace {

constexpr Sint16 kStickDeadzone = 12000;

InputMapper::Binding defaultBinding(const emu::ButtonInfo& button)
{
    using SB = emu::StandardButton;
    InputMapper::Binding b;
    switch (button.hint) {
    case SB::Up:     b = {SDL_SCANCODE_UP, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_AXIS_LEFTY, -1}; break;
    case SB::Down:   b = {SDL_SCANCODE_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_AXIS_LEFTY, +1}; break;
    case SB::Left:   b = {SDL_SCANCODE_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_AXIS_LEFTX, -1}; break;
    case SB::Right:  b = {SDL_SCANCODE_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_AXIS_LEFTX, +1}; break;
    case SB::A:      b.key = SDL_SCANCODE_X;      b.padButton = SDL_GAMEPAD_BUTTON_EAST; break;
    case SB::B:      b.key = SDL_SCANCODE_Z;      b.padButton = SDL_GAMEPAD_BUTTON_SOUTH; break;
    case SB::X:      b.key = SDL_SCANCODE_S;      b.padButton = SDL_GAMEPAD_BUTTON_NORTH; break;
    case SB::Y:      b.key = SDL_SCANCODE_A;      b.padButton = SDL_GAMEPAD_BUTTON_WEST; break;
    case SB::L:      b.key = SDL_SCANCODE_Q;      b.padButton = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER; break;
    case SB::R:      b.key = SDL_SCANCODE_W;      b.padButton = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER; break;
    case SB::Start:  b.key = SDL_SCANCODE_RETURN; b.padButton = SDL_GAMEPAD_BUTTON_START; break;
    case SB::Select: b.key = SDL_SCANCODE_RSHIFT; b.padButton = SDL_GAMEPAD_BUTTON_BACK; break;
    case SB::None:   break;
    }
    if (!button.defaultKey.empty())
        b.key = SDL_GetScancodeFromName(button.defaultKey.c_str());
    return b;
}

} // namespace

InputMapper::~InputMapper()
{
    for (SDL_Gamepad* pad : gamepads_)
        SDL_CloseGamepad(pad);
}

void InputMapper::setLayout(const emu::InputLayout& layout)
{
    layout_ = layout;
    bindings_.clear();
    for (const auto& button : layout.buttons)
        bindings_.push_back(defaultBinding(button));
}

void InputMapper::handleEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
        if (SDL_Gamepad* pad = SDL_OpenGamepad(event.gdevice.which))
            gamepads_.push_back(pad);
    } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
        auto it = std::find_if(gamepads_.begin(), gamepads_.end(),
                               [&](SDL_Gamepad* p) { return SDL_GetGamepadID(p) == event.gdevice.which; });
        if (it != gamepads_.end()) {
            SDL_CloseGamepad(*it);
            gamepads_.erase(it);
        }
    }
}

emu::InputState InputMapper::poll(int port, bool keyboardEnabled) const
{
    emu::InputState state;
    const bool* keys = (port == 0 && keyboardEnabled) ? SDL_GetKeyboardState(nullptr) : nullptr;
    SDL_Gamepad* pad = port < static_cast<int>(gamepads_.size()) ? gamepads_[static_cast<std::size_t>(port)] : nullptr;

    for (std::size_t i = 0; i < bindings_.size() && i < emu::InputLayout::kMaxButtons; ++i) {
        const Binding& b = bindings_[i];
        bool down = keys && b.key != SDL_SCANCODE_UNKNOWN && keys[b.key];
        if (pad) {
            if (b.padButton != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(pad, b.padButton))
                down = true;
            if (b.padAxis != SDL_GAMEPAD_AXIS_INVALID) {
                const Sint16 v = SDL_GetGamepadAxis(pad, b.padAxis);
                if ((b.axisDirection < 0 && v < -kStickDeadzone) || (b.axisDirection > 0 && v > kStickDeadzone))
                    down = true;
            }
        }
        state.set(i, down);
    }
    return state;
}

std::string InputMapper::describe(const Binding& binding)
{
    std::string text;
    if (binding.key != SDL_SCANCODE_UNKNOWN)
        text = SDL_GetScancodeName(binding.key);
    if (binding.padButton != SDL_GAMEPAD_BUTTON_INVALID) {
        if (!text.empty())
            text += "  /  ";
        text += std::string("pad ") + SDL_GetGamepadStringForButton(binding.padButton);
    }
    return text.empty() ? "(unbound)" : text;
}

} // namespace frontend
