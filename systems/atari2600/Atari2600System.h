#pragma once

// The Atari 2600 (VCS) as an emu::ISystem: a 6507 (a 6502 with 13 address lines and no
// interrupt pins), the TIA (video, audio, fire buttons, paddles), the 6532 RIOT (128 bytes of
// RAM, the interval timer, joystick directions and console switches) and the cartridge.
//
// Address decoding (13 bits): A12 = 1 cartridge; otherwise A7 = 0 TIA, A7 = 1 and A9 = 0 RIOT
// RAM, A7 = 1 and A9 = 1 RIOT ports and timer. Everything is mirrored over the 64 KB space.
//
// Timing: every bus access is one CPU cycle = three TIA colour clocks, run before the access.
// A write to WSYNC pulls RDY low, which stops the 6507 at its next read cycle until the TIA
// reaches the end of the line. There is no frame interrupt: the program draws every line
// itself and signals a new frame with VSYNC, so runFrame() runs until the TIA reports one.
//
// NTSC or PAL is detected when a cartridge is loaded (by running it briefly and counting the
// lines per frame) unless the TV standard option forces one; it selects the palette, the
// visible window and the frame rate.

#include "A26Cartridge.h"
#include "A26Debugger.h"
#include "Tia.h"
#include "TiaAudio.h"

#include "emu/ISystem.h"
#include "emu/cpu/Mos6502.h"
#include "emu/io/Mos6532.h"

#include <array>
#include <cstdint>

namespace emu::systems::atari2600 {

class Atari2600System;

// The 6507's view of the machine.
struct A26Bus {
    Atari2600System* sys = nullptr;
    std::uint8_t read(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);
};

class Atari2600System final : public ISystem {
public:
    enum Button : int { Up, Down, Left, Right, Fire, GameReset, GameSelect };
    enum class Controller : std::uint8_t { Joystick, Paddles };

    static constexpr std::uint32_t kNtscColourClock = 3579545; // Hz; the CPU runs at a third
    static constexpr std::uint32_t kPalColourClock = 3546894;
    static constexpr int kSampleRate = 48000;
    // Paddle range, in scan lines the INPT0-3 capacitor takes to charge (fully clockwise to
    // fully anticlockwise).
    static constexpr int kPaddleMinLines = 2;
    static constexpr int kPaddleMaxLines = 190;
    // Knob movement per frame while Left / Right is held (of the 65536-unit range).
    static constexpr int kPaddleButtonSpeed = 1024;

    Atari2600System();

    const SystemInfo& info() const override { return info_; }
    LoadResult loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) override;
    void reset(bool hard) override;
    void runFrame() override;
    void setInput(int port, const InputState& state) override;
    FrameView frame() const override;
    std::size_t readAudio(std::span<std::int16_t> out) override { return audioOut_.read(out); }
    void saveState(StateWriter& out) const override;
    void loadState(StateReader& in) override;
    int getOption(std::string_view id) const override;
    void setOption(std::string_view id, int choice) override;
    IDebugger* debugger() override { return &debugger_; }

    // For tests and the debugger.
    cpu::Mos6502<A26Bus>& cpu() { return cpu_; }
    Tia& tia() { return tia_; }
    const Tia& tia() const { return tia_; }
    TiaAudio& audio() { return audio_; }
    io::Mos6532& riot() { return riot_; }
    const io::Mos6532& riot() const { return riot_; }
    Cartridge& cartridge() { return cart_; }
    const Cartridge& cartridge() const { return cart_; }
    bool pal() const { return pal_; }
    // Reads memory the way the CPU would, without side effects.
    std::uint8_t peek(std::uint16_t address) const;
    // CPU cycles since power-on, including the ones spent waiting for WSYNC.
    std::uint64_t cycles() const { return cycles_; }

private:
    friend struct A26Bus;
    friend class A26Debugger;

    std::uint8_t busRead(std::uint16_t address);
    void busWrite(std::uint16_t address, std::uint8_t value);
    void cycle();
    void runAudio();
    void applyTvStandard();
    void detectTvStandard();
    void updateSwitches();
    void updatePorts();
    void powerOnRam();
    void turnPaddlesWithButtons();
    int paddlePosition(int port) const;

    SystemInfo info_;
    A26Bus bus_{this};
    cpu::Mos6502<A26Bus> cpu_{bus_, cpu::Mos6502Variant::Nmos};
    Tia tia_;
    TiaAudio audio_;
    io::Mos6532 riot_;
    Cartridge cart_;

    std::uint8_t dataBus_ = 0;     // last value on the data bus (undriven TIA bits read it)
    std::uint64_t cycles_ = 0;
    std::uint64_t audioClock_ = 0; // TIA colour clock up to which audio has been generated

    // Options.
    int tvOption_ = 0;             // 0 auto, 1 NTSC, 2 PAL
    bool pal_ = false;
    Controller controller_ = Controller::Joystick;
    std::array<bool, 2> difficultyA_{false, false};
    bool blackAndWhite_ = false;

    std::array<InputState, 2> input_{};
    std::array<std::int32_t, 2> knobOffset_{};
    int flickerOption_ = 2; // frames blended for display: 0 = 1, 1 = 2, 2 = 4 // paddle turned with Left / Right, added to the axis
    std::uint64_t seed_ = 0;
    AudioBuffer audioOut_;
    bool loaded_ = false;

    DebugControl debug_;
    A26Debugger debugger_{*this};
};

} // namespace emu::systems::atari2600
