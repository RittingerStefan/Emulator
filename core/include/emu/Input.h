#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace emu {

// Hint telling the frontend what a system button roughly corresponds to on a modern
// gamepad / keyboard, so default bindings can be derived without per-system frontend code.
enum class StandardButton : std::uint8_t {
    None, // no obvious equivalent (keypad keys, keyboard keys): use ButtonInfo::defaultKey
    Up,
    Down,
    Left,
    Right,
    // Face buttons use Nintendo positions, which most retro systems follow:
    A,      // right face button   (gamepad east,  keyboard X)
    B,      // bottom face button  (gamepad south, keyboard Z)
    X,      // top face button     (gamepad north, keyboard S)
    Y,      // left face button    (gamepad west,  keyboard A)
    L,
    R,
    Start,
    Select,
};

struct ButtonInfo {
    std::string name;                         // shown in the UI, e.g. "A", "Fire", "Key 7"
    StandardButton hint = StandardButton::None;
    std::string defaultKey;                   // optional keyboard key name (SDL naming, e.g. "Q")
};

// An analogue control, e.g. a paddle knob. The frontend drives it with the mouse (port 1) and
// the gamepad's left stick; InputState::axes[i] holds its position.
struct AxisInfo {
    std::string name; // shown in the UI, e.g. "Paddle"
};

// Describes one controller; every port uses the same layout. Bit i of
// InputState::buttons corresponds to buttons[i], InputState::axes[i] to axes[i].
struct InputLayout {
    static constexpr std::size_t kMaxButtons = 64;
    static constexpr std::size_t kMaxAxes = 4;

    int ports = 1;
    std::vector<ButtonInfo> buttons;
    std::vector<AxisInfo> axes; // usually empty
};

struct InputState {
    std::uint64_t buttons = 0;
    std::array<std::int16_t, 4> axes{}; // analogue inputs (paddles, sticks), -32768..32767

    bool pressed(std::size_t index) const { return (buttons >> index) & 1u; }
    void set(std::size_t index, bool down)
    {
        if (down)
            buttons |= std::uint64_t{1} << index;
        else
            buttons &= ~(std::uint64_t{1} << index);
    }
};

} // namespace emu
