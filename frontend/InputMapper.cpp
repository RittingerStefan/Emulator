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
    capture_.reset();
    mouseAxis_ = 0.0f;
    resetToDefaults();
}

void InputMapper::addMouseMotion(float dx)
{
    if (layout_.axes.empty())
        return;
    mouseAxis_ = std::clamp(mouseAxis_ + dx * static_cast<float>(mouseSensitivity_), -32768.0f, 32767.0f);
}

void InputMapper::setMouseSensitivity(int unitsPerPixel)
{
    mouseSensitivity_ = std::clamp(unitsPerPixel, kMinMouseSensitivity, kMaxMouseSensitivity);
}

void InputMapper::resetToDefaults()
{
    bindings_.clear();
    for (const auto& button : layout_.buttons)
        bindings_.push_back(defaultBinding(button));
}

void InputMapper::setBinding(std::size_t button, const Binding& binding)
{
    if (button < bindings_.size())
        bindings_[button] = binding;
}

void InputMapper::load(const Settings& settings, const std::string& systemId)
{
    setMouseSensitivity(settings.getInt("input." + systemId + ".mouse_sensitivity", 256));
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        const std::string prefix = "input." + systemId + "." + layout_.buttons[i].name + ".";
        Binding& b = bindings_[i];
        // A stored empty value means "explicitly unbound"; a missing key keeps the default.
        const std::string none = "\x01";
        if (const auto key = settings.getString(prefix + "key", none); key != none)
            b.key = key.empty() ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(key.c_str());
        if (const auto pad = settings.getString(prefix + "pad", none); pad != none)
            b.padButton = pad.empty() ? SDL_GAMEPAD_BUTTON_INVALID : SDL_GetGamepadButtonFromString(pad.c_str());
        if (const auto axis = settings.getString(prefix + "axis", none); axis != none) {
            b.padAxis = SDL_GAMEPAD_AXIS_INVALID;
            b.axisDirection = 0;
            if (axis.size() > 1 && (axis[0] == '+' || axis[0] == '-')) {
                b.padAxis = SDL_GetGamepadAxisFromString(axis.c_str() + 1);
                b.axisDirection = axis[0] == '+' ? 1 : -1;
            }
        }
    }
}

void InputMapper::save(Settings& settings, const std::string& systemId) const
{
    if (!layout_.axes.empty())
        settings.setInt("input." + systemId + ".mouse_sensitivity", mouseSensitivity_);
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        const std::string prefix = "input." + systemId + "." + layout_.buttons[i].name + ".";
        const Binding& b = bindings_[i];
        settings.setString(prefix + "key", b.key == SDL_SCANCODE_UNKNOWN ? "" : SDL_GetScancodeName(b.key));
        const char* pad = b.padButton == SDL_GAMEPAD_BUTTON_INVALID ? nullptr : SDL_GetGamepadStringForButton(b.padButton);
        settings.setString(prefix + "pad", pad ? pad : "");
        const char* axis = b.padAxis == SDL_GAMEPAD_AXIS_INVALID ? nullptr : SDL_GetGamepadStringForAxis(b.padAxis);
        settings.setString(prefix + "axis", axis ? std::string(b.axisDirection < 0 ? "-" : "+") + axis : std::string());
    }
}

void InputMapper::beginCapture(std::size_t button, CaptureDevice device)
{
    if (button < bindings_.size())
        capture_ = Capture{button, device};
}

bool InputMapper::handleCapture(const SDL_Event& event, bool& changed)
{
    changed = false;
    if (!capture_)
        return false;
    Binding& b = bindings_[capture_->button];
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat)
            return true;
        if (event.key.scancode == SDL_SCANCODE_ESCAPE) {
            capture_.reset();
        } else if (capture_->device == CaptureDevice::Keyboard) {
            b.key = event.key.scancode;
            changed = true;
            capture_.reset();
        }
        return true;
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (capture_->device == CaptureDevice::Gamepad) {
            b.padButton = static_cast<SDL_GamepadButton>(event.gbutton.button);
            b.padAxis = SDL_GAMEPAD_AXIS_INVALID;
            b.axisDirection = 0;
            changed = true;
            capture_.reset();
        }
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (capture_->device == CaptureDevice::Gamepad && (event.gaxis.value > 20000 || event.gaxis.value < -20000)) {
            b.padAxis = static_cast<SDL_GamepadAxis>(event.gaxis.axis);
            b.axisDirection = event.gaxis.value > 0 ? 1 : -1;
            b.padButton = SDL_GAMEPAD_BUTTON_INVALID;
            changed = true;
            capture_.reset();
        }
        return true;
    default:
        return false;
    }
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
    if (port == 0 && !layout_.axes.empty())
        state.axes[0] = static_cast<std::int16_t>(mouseAxis_);
    return state;
}

std::string InputMapper::describeKey(const Binding& binding)
{
    return binding.key == SDL_SCANCODE_UNKNOWN ? std::string("-") : std::string(SDL_GetScancodeName(binding.key));
}

std::string InputMapper::describePad(const Binding& binding)
{
    std::string text;
    if (binding.padButton != SDL_GAMEPAD_BUTTON_INVALID)
        text = SDL_GetGamepadStringForButton(binding.padButton);
    if (binding.padAxis != SDL_GAMEPAD_AXIS_INVALID) {
        if (!text.empty())
            text += " / ";
        text += std::string(SDL_GetGamepadStringForAxis(binding.padAxis)) + (binding.axisDirection < 0 ? "-" : "+");
    }
    return text.empty() ? "-" : text;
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
