#include "Atari2600System.h"

#include "emu/SystemRegistry.h"

#include <algorithm>

namespace emu::systems::atari2600 {

namespace {

constexpr int kLinesNtsc = 262;
constexpr int kLinesPal = 312;
constexpr int kDetectFrames = 30;

std::uint64_t splitMix(std::uint64_t& state)
{
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

} // namespace

std::uint8_t A26Bus::read(std::uint16_t address)
{
    if (sys->debug_.watchingMemory())
        sys->debug_.memoryAccess(address, false);
    return sys->busRead(address);
}

void A26Bus::write(std::uint16_t address, std::uint8_t value)
{
    if (sys->debug_.watchingMemory())
        sys->debug_.memoryAccess(address, true);
    sys->busWrite(address, value);
}

Atari2600System::Atari2600System()
{
    info_.id = "a26";
    info_.audio = {kSampleRate, 1};
    info_.input.ports = 2;
    info_.input.buttons = {
        {"Up", StandardButton::Up, {}},       {"Down", StandardButton::Down, {}},
        {"Left", StandardButton::Left, {}},   {"Right", StandardButton::Right, {}},
        {"Fire", StandardButton::B, {}},      {"Reset", StandardButton::Start, {}},
        {"Select", StandardButton::Select, {}},
    };
    info_.input.axes = {{"Paddle"}};
    info_.options = {
        {"tv", "TV standard", "NTSC (60 Hz) or PAL (50 Hz) timing and colours. Auto decides from the lines per frame.",
         {"Auto", "NTSC", "PAL"}, 0},
        {"controller", "Controllers", "Joysticks, or paddles (the analogue stick or mouse turns the knob; player 1 and 2 "
         "use the two paddles of the left jack; Left / Right turn them too).", {"Joystick", "Paddles"}, 0},
        {"left_difficulty", "Left difficulty", "The P0 difficulty switch: B (beginner) or A (advanced).", {"B", "A"}, 0},
        {"right_difficulty", "Right difficulty", "The P1 difficulty switch: B (beginner) or A (advanced).", {"B", "A"}, 0},
        {"tv_type", "TV type switch", "The console's Color / B&W switch; some games use it as a pause switch.",
         {"Color", "B&W"}, 0},
        {"flicker", "Flicker reduction",
         "Many games show some objects only on every 2nd or 4th frame (Pac-Man's ghosts, Asteroids), which a CRT's "
         "afterglow smoothed out but which flickers hard on a modern screen. This keeps them lit until they are "
         "drawn again (up to 2 or 4 frames). Not every game may look perfect with it. Off shows every frame as the "
         "console drew it; avoid Off if "
         "flashing images affect you.",
         {"Off", "2 frames", "4 frames"}, 2},
    };
    info_.stateVersion = 3;
    applyTvStandard();
}

LoadResult Atari2600System::loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options)
{
    std::string error;
    if (!cart_.load(rom, error))
        return LoadResult::failure(error);
    seed_ = options.entropySeed;
    loaded_ = true;
    debugger_.cartridgeChanged();
    detectTvStandard();
    reset(true);
    return LoadResult::success();
}

void Atari2600System::applyTvStandard()
{
    const std::uint32_t clock = pal_ ? kPalColourClock : kNtscColourClock;
    tia_.setPal(pal_);
    tia_.setTopLine(pal_ ? Tia::kTopLinePal : Tia::kTopLine);
    audio_.setConfig({clock, kSampleRate});
    // A TIA pixel is two colour clocks of a 3.58 MHz (or 3.55 MHz) dot clock: 12/7 of a square
    // pixel, as the NES's 5.37 MHz pixels are 8/7.
    info_.video = {Tia::kWidth, Tia::kHeight, double(clock) / (Tia::kClocksPerLine * (pal_ ? kLinesPal : kLinesNtsc)),
                   12.0 / 7.0};
}

void Atari2600System::detectTvStandard()
{
    if (tvOption_ != 0) {
        pal_ = tvOption_ == 2;
        applyTvStandard();
        return;
    }
    // Run the game for a moment and count its lines per frame (PAL games draw ~312).
    pal_ = false;
    applyTvStandard();
    reset(true);
    std::vector<int> lines;
    for (int i = 0; i < kDetectFrames; ++i) {
        runFrame();
        if (i >= kDetectFrames / 2)
            lines.push_back(tia_.linesInLastFrame());
    }
    std::ranges::sort(lines);
    pal_ = lines[lines.size() / 2] >= 287;
    applyTvStandard();
}

void Atari2600System::powerOnRam()
{
    // RAM powers up with random contents; derive them from the seed so runs are reproducible.
    std::uint64_t state = seed_;
    for (auto& b : riot_.ram())
        b = static_cast<std::uint8_t>(splitMix(state));
}

void Atari2600System::reset(bool hard)
{
    if (!loaded_)
        return;
    if (hard) {
        tia_.reset();
        audio_.reset();
        riot_.reset();
        powerOnRam();
        for (auto& b : cart_.ram())
            b = 0;
        cart_.reset();
        cycles_ = 0;
        audioClock_ = 0;
        dataBus_ = 0;
        knobOffset_ = {};
        updatePorts();
        cpu_.cycles = 0;
        cpu_.powerOn();
    } else {
        // The 2600 has no reset line on the cartridge port: power cycling is the only reset.
        // A soft reset restarts the CPU and the bank selection, keeping RAM.
        cart_.reset();
        cpu_.reset();
    }
    audioOut_.clear();
    debug_.resetExecution();
}

// --- options and input ---------------------------------------------------------------------

int Atari2600System::getOption(std::string_view id) const
{
    if (id == "tv")
        return tvOption_;
    if (id == "controller")
        return controller_ == Controller::Paddles ? 1 : 0;
    if (id == "left_difficulty")
        return difficultyA_[0] ? 1 : 0;
    if (id == "right_difficulty")
        return difficultyA_[1] ? 1 : 0;
    if (id == "tv_type")
        return blackAndWhite_ ? 1 : 0;
    if (id == "flicker")
        return flickerOption_;
    return -1;
}

FrameView Atari2600System::frame() const
{
    static constexpr int kFrames[] = {1, 2, 4};
    return tia_.picture(kFrames[flickerOption_]);
}

void Atari2600System::setOption(std::string_view id, int choice)
{
    if (id == "flicker") { // display only: not part of the machine's state
        if (choice >= 0 && choice <= 2)
            flickerOption_ = choice;
        return;
    }
    if (id == "tv" && choice >= 0 && choice <= 2) {
        if (choice != tvOption_) {
            tvOption_ = choice;
            if (choice != 0) {
                pal_ = choice == 2;
                applyTvStandard();
            } else if (loaded_) {
                detectTvStandard();
                reset(true);
            }
        }
    } else if (choice != 0 && choice != 1) {
        return;
    } else if (id == "controller") {
        controller_ = choice == 1 ? Controller::Paddles : Controller::Joystick;
    } else if (id == "left_difficulty") {
        difficultyA_[0] = choice == 1;
    } else if (id == "right_difficulty") {
        difficultyA_[1] = choice == 1;
    } else if (id == "tv_type") {
        blackAndWhite_ = choice == 1;
    }
    updatePorts();
}

void Atari2600System::setInput(int port, const InputState& state)
{
    if (port < 0 || port > 1)
        return;
    InputState s = state;
    // A real joystick cannot press opposite directions.
    const auto both = [&](int a, int b) { return s.pressed(static_cast<std::size_t>(a)) && s.pressed(static_cast<std::size_t>(b)); };
    if (both(Up, Down)) {
        s.set(Up, false);
        s.set(Down, false);
    }
    if (both(Left, Right)) {
        s.set(Left, false);
        s.set(Right, false);
    }
    input_[static_cast<std::size_t>(port)] = s;
    updatePorts();
}

void Atari2600System::updatePorts()
{
    const auto pressed = [&](int port, int button) { return input_[static_cast<std::size_t>(port)].pressed(static_cast<std::size_t>(button)); };

    // SWCHA: player 0 in D7-D4 (right, left, down, up), player 1 in D3-D0; active low.
    // With paddles, D7 and D6 are the fire buttons of paddles 0 and 1.
    std::uint8_t swcha = 0xFF;
    if (controller_ == Controller::Joystick) {
        for (int p = 0; p < 2; ++p) {
            const int shift = p == 0 ? 4 : 0;
            if (pressed(p, Up)) swcha &= static_cast<std::uint8_t>(~(0x1 << shift));
            if (pressed(p, Down)) swcha &= static_cast<std::uint8_t>(~(0x2 << shift));
            if (pressed(p, Left)) swcha &= static_cast<std::uint8_t>(~(0x4 << shift));
            if (pressed(p, Right)) swcha &= static_cast<std::uint8_t>(~(0x8 << shift));
            tia_.setFireButton(p, pressed(p, Fire));
        }
        for (int i = 0; i < 4; ++i)
            tia_.setPaddleChargeTime(i, -1);
    } else {
        for (int p = 0; p < 2; ++p) {
            if (pressed(p, Fire))
                swcha &= static_cast<std::uint8_t>(~(p == 0 ? 0x80 : 0x40));
            tia_.setFireButton(p, false);
            // Clockwise (positive axis) lowers the resistance, so the capacitor charges sooner.
            const double turn = (32767.0 - paddlePosition(p)) / 65535.0; // 0 = fully clockwise
            const double lines = kPaddleMinLines + turn * (kPaddleMaxLines - kPaddleMinLines);
            tia_.setPaddleChargeTime(p, static_cast<std::int64_t>(lines * Tia::kClocksPerLine));
        }
        tia_.setPaddleChargeTime(2, -1);
        tia_.setPaddleChargeTime(3, -1);
    }
    riot_.setPortAInput(swcha);
    updateSwitches();
}

int Atari2600System::paddlePosition(int port) const
{
    const auto p = static_cast<std::size_t>(port);
    return std::clamp(input_[p].axes[0] + knobOffset_[p], -32768, 32767);
}

void Atari2600System::turnPaddlesWithButtons()
{
    if (controller_ != Controller::Paddles)
        return;
    for (std::size_t p = 0; p < 2; ++p) {
        int delta = 0;
        if (input_[p].pressed(static_cast<std::size_t>(Left)))
            delta -= kPaddleButtonSpeed;
        if (input_[p].pressed(static_cast<std::size_t>(Right)))
            delta += kPaddleButtonSpeed;
        // Keep the knob (axis + offset) within its range, so turning back responds at once.
        const int axis = input_[p].axes[0];
        knobOffset_[p] = std::clamp(knobOffset_[p] + delta, -32768 - axis, 32767 - axis);
    }
    updatePorts();
}

void Atari2600System::updateSwitches()
{
    // SWCHB: D0 Reset and D1 Select (0 = pressed), D3 colour (1) / B&W (0), D6 / D7 the P0 / P1
    // difficulty (1 = A). The other bits are not connected and read as 1.
    std::uint8_t swchb = 0xFF;
    if (input_[0].pressed(GameReset) || input_[1].pressed(GameReset))
        swchb &= 0xFE;
    if (input_[0].pressed(GameSelect) || input_[1].pressed(GameSelect))
        swchb &= 0xFD;
    if (blackAndWhite_)
        swchb &= 0xF7;
    if (!difficultyA_[0])
        swchb &= 0xBF;
    if (!difficultyA_[1])
        swchb &= 0x7F;
    riot_.setPortBInput(swchb);
}

// --- bus ---------------------------------------------------------------------------------------

void Atari2600System::cycle()
{
    tia_.tick();
    tia_.tick();
    tia_.tick();
    riot_.tick();
    ++cycles_;
}

std::uint8_t Atari2600System::busRead(std::uint16_t address)
{
    // RDY low (after a WSYNC write) stops the 6507 at a read cycle until the line ends.
    while (tia_.rdyLow()) {
        cycle();
        ++cpu_.cycles;
    }
    cycle();
    address &= 0x1FFF;
    std::uint8_t value;
    if (address & 0x1000)
        value = cart_.read(address, dataBus_);
    else if (!(address & 0x80))
        value = static_cast<std::uint8_t>((tia_.read(static_cast<std::uint8_t>(address)) & 0xC0) | (dataBus_ & 0x3F));
    else
        value = riot_.read(address);
    cart_.snoop(address, value, false);
    dataBus_ = value;
    return value;
}

void Atari2600System::busWrite(std::uint16_t address, std::uint8_t value)
{
    cycle();
    address &= 0x1FFF;
    if (address & 0x1000) {
        cart_.write(address, value);
    } else if (!(address & 0x80)) {
        const auto reg = static_cast<std::uint8_t>(address & 0x3F);
        if (reg >= 0x15 && reg <= 0x1A) {
            runAudio(); // the old settings apply up to now
            audio_.write(reg, value);
        } else {
            tia_.write(reg, value);
        }
    } else {
        riot_.write(address, value);
    }
    cart_.snoop(address, value, true);
    dataBus_ = value;
}

std::uint8_t Atari2600System::peek(std::uint16_t address) const
{
    address &= 0x1FFF;
    if (address & 0x1000)
        return cart_.peek(address);
    if (!(address & 0x80))
        return static_cast<std::uint8_t>((tia_.peek(static_cast<std::uint8_t>(address)) & 0xC0) | (dataBus_ & 0x3F));
    return riot_.peek(address);
}

void Atari2600System::runAudio()
{
    const std::uint64_t now = tia_.clock();
    if (now > audioClock_)
        audio_.run(static_cast<std::uint32_t>(now - audioClock_), audioOut_);
    audioClock_ = now;
}

// --- frame loop ------------------------------------------------------------------------------

void Atari2600System::runFrame()
{
    if (!loaded_)
        return;
    for (;;) {
        // Breaks are checked before the frame counts as complete: the frame ends with a write
        // (to VSYNC), and a watchpoint that write hits belongs to this frame, not the next.
        if (debug_.active() && debug_.shouldStop(cpu_.pc))
            return;
        if (tia_.frameDone()) {
            tia_.clearFrameDone();
            break;
        }
        cpu_.step();
    }
    runAudio();
    turnPaddlesWithButtons(); // once per completed frame
}

// --- state -------------------------------------------------------------------------------------

void Atari2600System::saveState(StateWriter& out) const
{
    out.section("a26");
    cpu::Mos6502<A26Bus>::serialize(cpu_, out);
    Tia::serialize(tia_, out);
    TiaAudio::serialize(audio_, out);
    io::Mos6532::serialize(riot_, out);
    Cartridge::serialize(cart_, out);
    out.section("a26.bus");
    out.io(dataBus_);
    out.io(cycles_);
    out.io(audioClock_);
    out.io(tvOption_);
    out.io(pal_);
    out.io(controller_);
    out.io(difficultyA_);
    out.io(blackAndWhite_);
    out.io(input_);
    out.io(knobOffset_);
}

void Atari2600System::loadState(StateReader& in)
{
    const std::size_t cartRam = cart_.ram().size();
    in.section("a26");
    cpu::Mos6502<A26Bus>::serialize(cpu_, in);
    Tia::serialize(tia_, in);
    TiaAudio::serialize(audio_, in);
    io::Mos6532::serialize(riot_, in);
    Cartridge::serialize(cart_, in);
    if (cart_.ram().size() != cartRam)
        throw StateError("save state: cartridge RAM size does not match this cartridge");
    in.section("a26.bus");
    in.io(dataBus_);
    in.io(cycles_);
    in.io(audioClock_);
    in.io(tvOption_);
    in.io(pal_);
    in.io(controller_);
    in.io(difficultyA_);
    in.io(blackAndWhite_);
    in.io(input_);
    in.io(knobOffset_);
    if (tvOption_ < 0 || tvOption_ > 2 || audioClock_ > tia_.clock())
        throw StateError("save state: inconsistent Atari 2600 state");
    applyTvStandard();
    updatePorts();
    audioOut_.clear();
    debug_.resetExecution();
}

// --- registration ----------------------------------------------------------------------------

void registerSystem(SystemRegistry& registry)
{
    registry.add({
        .id = "a26",
        .name = "Atari 2600",
        .extensions = {".a26", ".bin"},
        .romOptional = false,
        // 2600 images have no header. .bin is a generic extension, so it is only claimed for
        // images of a size (and with signatures) a 2600 cartridge can have.
        .probe = [](std::span<const std::uint8_t> rom, std::string_view extension) {
            if (extension == ".a26")
                return ProbeScore::Extension;
            Cartridge::Type type{};
            std::string error;
            if (extension == ".bin" && rom.size() <= 64 * 1024 && Cartridge::detect(rom, type, error))
                return ProbeScore::Extension;
            return ProbeScore::No;
        },
        .create = [] { return std::make_unique<Atari2600System>(); },
    });
}

} // namespace emu::systems::atari2600
