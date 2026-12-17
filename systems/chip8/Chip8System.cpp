#include "Chip8System.h"

#include "emu/SystemRegistry.h"

#include <array>
#include <string>

namespace emu::systems::chip8 {

namespace {

// Instructions executed per 60 Hz frame. The COSMAC VIP managed roughly 10-15.
constexpr std::array<int, 7> kSpeeds = {7, 11, 15, 30, 100, 500, 1000};
constexpr int kDefaultSpeed = 2; // 15 per frame = 900 instructions per second

constexpr Pixel kOn = rgb(0xE8, 0xE8, 0xE8);
constexpr Pixel kOff = rgb(0x10, 0x10, 0x18);

Quirks quirksFor(int profile)
{
    return profile == Chip8System::Modern ? Quirks::modern() : Quirks::cosmacVip();
}

} // namespace

Chip8System::Chip8System()
{
    info_.id = "chip8";
    info_.video = {Machine::kWidth, Machine::kHeight, kFps, 1.0};
    info_.audio = {kSampleRate, 1};

    // The COSMAC VIP hex keypad, mapped to the usual 4x4 block of a PC keyboard:
    //   1 2 3 C        1 2 3 4
    //   4 5 6 D   ->   Q W E R
    //   7 8 9 E        A S D F
    //   A 0 B F        Z X C V
    // Keys 2/4/6/8/5 are the most common "arrows + action" in games, so they also get
    // gamepad hints (the keyboard keeps the hex layout).
    static constexpr std::array<const char*, 16> kKeyboard = {"X", "1", "2", "3", "Q", "W", "E", "A",
                                                              "S", "D", "Z", "C", "4", "R", "F", "V"};
    info_.input.ports = 1;
    for (int k = 0; k < 16; ++k) {
        StandardButton hint = StandardButton::None;
        switch (k) {
        case 0x2: hint = StandardButton::Up; break;
        case 0x8: hint = StandardButton::Down; break;
        case 0x4: hint = StandardButton::Left; break;
        case 0x6: hint = StandardButton::Right; break;
        case 0x5: hint = StandardButton::A; break;
        default: break;
        }
        const char hex = "0123456789ABCDEF"[k];
        info_.input.buttons.push_back({std::string("Key ") + hex, hint, kKeyboard[static_cast<std::size_t>(k)]});
    }

    SystemOption profile;
    profile.id = "profile";
    profile.name = "Compatibility";
    profile.description = "Interpreter quirks. Programs from the 1970s/80s expect the COSMAC VIP; most\n"
                          "newer programs (and anything written for CHIP-48/SUPER-CHIP) expect Modern.";
    profile.choices = {"COSMAC VIP (original)", "Modern (CHIP-48 / SUPER-CHIP)"};
    profile.defaultChoice = CosmacVip;
    info_.options.push_back(profile);

    SystemOption speed;
    speed.id = "speed";
    speed.name = "Speed";
    speed.description = "Instructions executed per frame (60 frames per second).";
    for (int s : kSpeeds)
        speed.choices.push_back(std::to_string(s) + " per frame");
    speed.defaultChoice = kDefaultSpeed;
    info_.options.push_back(speed);

    speed_ = kDefaultSpeed;
    info_.stateVersion = 2; // 2: instructions executed in the current frame
    machine_.debug = &debug_;
    frame_.resize(Machine::kWidth, Machine::kHeight);
}

LoadResult Chip8System::loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options)
{
    if (rom.empty())
        return LoadResult::failure("the ROM is empty");
    if (rom.size() > Machine::kMaxProgramSize)
        return LoadResult::failure("the ROM is " + std::to_string(rom.size()) + " bytes; CHIP-8 programs can be at most " +
                                   std::to_string(Machine::kMaxProgramSize));
    rom_.assign(rom.begin(), rom.end());
    seed_ = options.entropySeed;
    reset(true);
    return LoadResult::success();
}

void Chip8System::reset(bool)
{
    // CHIP-8 has no reset button: both kinds restart the program from a cleared machine.
    // The seed advances so a reset does not replay the same random numbers.
    machine_.reset(rom_, seed_++);
    machine_.quirks = quirksFor(profile_);
    tonePhase_ = 0;
    executed_ = 0;
    audio_.clear();
    debug_.resetExecution();
    render();
}

void Chip8System::setInput(int port, const InputState& state)
{
    if (port == 0)
        machine_.setKeys(static_cast<std::uint16_t>(state.buttons & 0xFFFF));
}

int Chip8System::instructionsPerFrame() const
{
    return kSpeeds[static_cast<std::size_t>(speed_)];
}

void Chip8System::runFrame()
{
    const int budget = instructionsPerFrame();
    while (executed_ < budget) {
        // While FX0A waits for a key, steps only poll the keypad: no instruction to stop at.
        if (debug_.active() && !machine_.waitingForKey() && debug_.shouldStop(machine_.pc)) {
            render();
            return;
        }
        ++executed_;
        if (machine_.step() == Machine::StepResult::EndFrame)
            break;
    }
    executed_ = 0;

    const bool soundOn = machine_.soundActive();
    machine_.tickTimers();
    generateAudio(soundOn);
    render();
}

void Chip8System::generateAudio(bool soundOn)
{
    constexpr int kSamplesPerFrame = static_cast<int>(kSampleRate / kFps);
    constexpr std::uint32_t kStep = static_cast<std::uint32_t>((std::uint64_t{kToneHz} << 16) / kSampleRate);
    for (int s = 0; s < kSamplesPerFrame; ++s) {
        std::int16_t sample = 0;
        if (soundOn) {
            tonePhase_ = (tonePhase_ + kStep) & 0xFFFF;
            sample = tonePhase_ < 0x8000 ? 2500 : -2500;
        }
        audio_.push(sample);
    }
}

void Chip8System::render()
{
    for (int y = 0; y < Machine::kHeight; ++y) {
        Pixel* row = frame_.row(y);
        for (int x = 0; x < Machine::kWidth; ++x)
            row[x] = machine_.pixel(x, y) ? kOn : kOff;
    }
}

void Chip8System::loadState(StateReader& in)
{
    serialize(*this, in);
    if (profile_ < 0 || profile_ >= ProfileCount || speed_ < 0 || speed_ >= static_cast<int>(kSpeeds.size()) ||
        executed_ < 0)
        throw StateError("chip8: option value out of range");
    debug_.resetExecution();
    render();
}

int Chip8System::getOption(std::string_view id) const
{
    if (id == "profile")
        return profile_;
    if (id == "speed")
        return speed_;
    return -1;
}

void Chip8System::setOption(std::string_view id, int choice)
{
    if (id == "profile" && choice >= 0 && choice < ProfileCount) {
        profile_ = choice;
        machine_.quirks = quirksFor(profile_);
    } else if (id == "speed" && choice >= 0 && choice < static_cast<int>(kSpeeds.size())) {
        speed_ = choice;
    }
}

void registerSystem(SystemRegistry& registry)
{
    registry.add({
        .id = "chip8",
        .name = "CHIP-8",
        .extensions = {".ch8", ".c8"},
        .romOptional = false,
        .probe = {},
        .create = [] { return std::make_unique<Chip8System>(); },
    });
}

} // namespace emu::systems::chip8
