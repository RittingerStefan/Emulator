#include "GbSystem.h"

#include "emu/SystemRegistry.h"

#include <memory>

namespace emu::systems::gb {

GbSystem::GbSystem() {
    info_.id = "gb";
    info_.video = {GbPpu::kWidth, GbPpu::kHeight, kFps, 1};
    info_.audio = {kSampleRate, 2};
    info_.input.ports = 1;
    info_.input.buttons = {
        {"Up", StandardButton::Up, {}},        {"Down", StandardButton::Down, {}},
        {"Left", StandardButton::Left, {}},    {"Right", StandardButton::Right, {}},
        {"A", StandardButton::A, {}},          {"B", StandardButton::B, {}},
        {"Select", StandardButton::Select, {}}, {"Start", StandardButton::Start, {}},
    };
    info_.stateVersion = 1;
    frame_.resize(GbPpu::kWidth, GbPpu::kHeight);
}

LoadResult GbSystem::loadRom(std::span<const std::uint8_t> rom, const LoadOptions& options) {
    if(rom.empty()) {
        return LoadResult::failure("Empty rom.");
    }
    rom_.assign(rom.begin(), rom.end());
    reset(true);
    return LoadResult::success();

}

void GbSystem::reset(bool hard) {
    input_ = InputState {};
    audio_.clear();
    if (hard)
        frame_.fill(rgb(0, 0, 0));
}

void GbSystem::runFrame() {
    for(int i = 0; i < 804; ++i) { // 48000 / 59.73 samples per frame ~= 804
        audio_.push(0, 0);
    }
}

void GbSystem::setInput(int port, const InputState& state) {
    if(port == 0) {
        input_ = state;
    }
}

void GbSystem::saveState(StateWriter& out) const {}

void GbSystem::loadState(StateReader& in) {}

void registerSystem(SystemRegistry& registry) {
    registry.add({
        .id = "gb",
        .name = "Game Boy",
        .extensions = {".gb"},
        .romOptional = false,
        .create = [] {return std::make_unique<GbSystem>();},
    });
}

}