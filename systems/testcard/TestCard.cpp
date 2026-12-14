#include "TestCard.h"

#include "emu/SystemRegistry.h"
#include "emu/Util.h"

#include <algorithm>
#include <cstring>

namespace emu::systems::testcard {

TestCard::TestCard()
{
    info_.id = "testcard";
    info_.video = {kWidth, kHeight, kFps, 1.0};
    info_.audio = {kSampleRate, 1};
    info_.input.ports = 1;
    info_.input.buttons = {
        {"Up", StandardButton::Up, {}},       {"Down", StandardButton::Down, {}},
        {"Left", StandardButton::Left, {}},   {"Right", StandardButton::Right, {}},
        {"A", StandardButton::A, {}},         {"B", StandardButton::B, {}},
        {"Start", StandardButton::Start, {}}, {"Select", StandardButton::Select, {}},
    };
    info_.stateVersion = 1;
    frame_.resize(kWidth, kHeight);
}

LoadResult TestCard::loadRom(std::span<const std::uint8_t> rom, const LoadOptions&)
{
    paletteSeed_ = rom.empty() ? 0 : fnv1a64(rom);
    reset(true);
    return LoadResult::success();
}

void TestCard::reset(bool hard)
{
    state_ = State{};
    input_ = InputState{};
    audio_.clear();
    if (hard)
        frame_.fill(rgb(0, 0, 0));
    render();
}

void TestCard::setInput(int port, const InputState& state)
{
    if (port == 0)
        input_ = state;
}

void TestCard::runFrame()
{
    const auto pressedNow = [&](Button b) {
        return input_.pressed(b) && !((state_.previousButtons >> b) & 1u);
    };

    if (input_.pressed(Up))    state_.cursorY -= 2;
    if (input_.pressed(Down))  state_.cursorY += 2;
    if (input_.pressed(Left))  state_.cursorX -= 2;
    if (input_.pressed(Right)) state_.cursorX += 2;
    state_.cursorX = std::clamp(state_.cursorX, 8, kWidth - 8);
    state_.cursorY = std::clamp(state_.cursorY, 8, kHeight - 24);

    if (pressedNow(Start)) {
        state_.cursorX = kWidth / 2;
        state_.cursorY = kHeight / 2;
    }
    if (pressedNow(A))
        setPressCount(pressCount() + 1);

    generateAudio();
    render();

    state_.previousButtons = input_.buttons;
    ++state_.frameCount;
}

void TestCard::generateAudio()
{
    // 48000 / 60 = 800 samples per frame exactly.
    constexpr int kSamplesPerFrame = static_cast<int>(kSampleRate / kFps);
    const bool on = input_.pressed(A);
    const std::uint32_t freq = input_.pressed(B) ? 880 : 440;
    const std::uint32_t step = static_cast<std::uint32_t>((std::uint64_t{freq} << 16) / kSampleRate);

    for (int i = 0; i < kSamplesPerFrame; ++i) {
        std::int16_t sample = 0;
        if (on) {
            state_.tonePhase = (state_.tonePhase + step) & 0xFFFF;
            sample = state_.tonePhase < 0x8000 ? 3000 : -3000;
        }
        audio_.push(sample);
    }
}

void TestCard::render()
{
    // Eight colour bars scrolling left, tinted by the ROM seed.
    static constexpr Pixel kBars[8] = {
        rgb(255, 255, 255), rgb(255, 255, 0), rgb(0, 255, 255), rgb(0, 255, 0),
        rgb(255, 0, 255),   rgb(255, 0, 0),   rgb(0, 0, 255),   rgb(0, 0, 0),
    };
    const Pixel tint = static_cast<Pixel>(paletteSeed_) & 0x003F3F3Fu;
    const int scroll = static_cast<int>(state_.frameCount % kWidth);

    for (int y = 0; y < kHeight; ++y) {
        Pixel* row = frame_.row(y);
        for (int x = 0; x < kWidth; ++x)
            row[x] = kBars[((x + scroll) % kWidth) / (kWidth / 8)] ^ tint;
    }

    // Cursor square with a black outline: grey, red while A is held.
    const Pixel cursor = input_.pressed(A) ? rgb(255, 0, 0) : rgb(128, 128, 128);
    for (int dy = -6; dy <= 6; ++dy)
        for (int dx = -6; dx <= 6; ++dx) {
            const bool edge = dx == -6 || dx == 6 || dy == -6 || dy == 6;
            frame_.set(state_.cursorX + dx, state_.cursorY + dy, edge ? rgb(0, 0, 0) : cursor);
        }

    // Bottom strip: frame counter (top half) and battery-backed press counter (bottom half).
    const int frameBar = static_cast<int>(state_.frameCount % kWidth);
    const int pressBar = static_cast<int>(pressCount() % kWidth);
    for (int y = kHeight - 16; y < kHeight; ++y) {
        Pixel* row = frame_.row(y);
        const bool top = y < kHeight - 8;
        for (int x = 0; x < kWidth; ++x) {
            const bool lit = x < (top ? frameBar : pressBar);
            row[x] = lit ? (top ? rgb(80, 160, 255) : rgb(255, 200, 40)) : rgb(16, 16, 16);
        }
    }
}

std::uint32_t TestCard::pressCount() const
{
    std::uint32_t count = 0;
    std::memcpy(&count, battery_.data(), sizeof(count));
    return count;
}

void TestCard::setPressCount(std::uint32_t count)
{
    std::memcpy(battery_.data(), &count, sizeof(count));
}

void registerSystem(SystemRegistry& registry)
{
    registry.add({
        .id = "testcard",
        .name = "Test Card (development)",
        .extensions = {".tcard"},
        .romOptional = true,
        .probe = {},
        .create = [] { return std::make_unique<TestCard>(); },
    });
}

} // namespace emu::systems::testcard
