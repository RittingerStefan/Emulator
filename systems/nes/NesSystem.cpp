#include "NesSystem.h"

#include "Palette.h"

#include "emu/SystemRegistry.h"

#include <algorithm>
#include <cmath>

namespace emu::systems::nes {

namespace {

// Each CPU cycle is 3 PPU dots. Where the memory access falls among those dots decides
// races such as reading $2002 right as vblank starts (blargg ppu_vbl_nmi). The NMI line is
// seen one dot late (see nmiDelayed_).
constexpr int kPpuDotsBeforeRead = 1;
constexpr int kPpuDotsBeforeWrite = 2;

} // namespace

std::uint8_t CpuBus::read(std::uint16_t address) { return nes->cpuRead(address); }
void CpuBus::write(std::uint16_t address, std::uint8_t value) { nes->cpuWrite(address, value); }

NesSystem::NesSystem()
{
    info_.id = "nes";
    info_.video = {Ppu::kWidth, Ppu::kHeight, kFps, 8.0 / 7.0};
    info_.audio = {kSampleRate, 1};
    info_.input.ports = 2;
    info_.input.buttons = {
        {"A", StandardButton::A, {}},          {"B", StandardButton::B, {}},
        {"Select", StandardButton::Select, {}}, {"Start", StandardButton::Start, {}},
        {"Up", StandardButton::Up, {}},        {"Down", StandardButton::Down, {}},
        {"Left", StandardButton::Left, {}},    {"Right", StandardButton::Right, {}},
    };
    info_.stateVersion = 1;
    frame_.resize(Ppu::kWidth, Ppu::kHeight);
}

LoadResult NesSystem::loadRom(std::span<const std::uint8_t> rom, const LoadOptions&)
{
    Cartridge cart;
    if (auto result = parseINes(rom, cart); !result)
        return result;
    std::string error;
    auto mapper = Mapper::create(cart, error);
    if (!mapper)
        return LoadResult::failure(error);

    cart_ = std::move(cart);
    mapper_ = std::move(mapper);
    mapper_->cpuCycleCounter = &cpu_.cycles;
    ppu_.connect(mapper_.get());
    debugger_.cartridgeChanged();
    reset(true);
    return LoadResult::success();
}

void NesSystem::reset(bool hard)
{
    if (!mapper_)
        return;
    if (hard) {
        ram_.fill(0);
        openBus_ = 0;
        cycles_ = 0;
        strobe_ = false;
        shift_ = {};
        audioPhase_ = audioCount_ = 0;
        audioSum_ = highPassIn_ = highPassOut_ = 0;
        mapper_->reset(true);
    }
    oamDmaPending_ = false;
    ppu_.reset(hard);
    apu_.reset(hard);
    audio_.clear();
    debug_.resetExecution();
    if (hard)
        cpu_.powerOn();
    else
        cpu_.reset();
}

void NesSystem::setInput(int port, const InputState& state)
{
    if (port < 0 || port > 1)
        return;
    auto b = static_cast<std::uint8_t>(state.buttons & 0xFF);
    // A real d-pad cannot press opposite directions; some games misbehave if it happens.
    if ((b & (1 << Up)) && (b & (1 << Down)))
        b &= static_cast<std::uint8_t>(~((1 << Up) | (1 << Down)));
    if ((b & (1 << Left)) && (b & (1 << Right)))
        b &= static_cast<std::uint8_t>(~((1 << Left) | (1 << Right)));
    buttons_[static_cast<std::size_t>(port)] = b;
}

void NesSystem::runFrame()
{
    if (!mapper_)
        return;
    ppu_.clearFrameReady();
    while (!ppu_.frameReady()) {
        // Breakpoints apply to instructions, not to interrupt entry sequences.
        if (debug_.active() && !cpu_.interruptPending() && debug_.shouldStop(cpu_.pc)) {
            renderFrame(); // the partly drawn picture
            return;
        }
        cpu_.step();
    }
    renderFrame();
}

void NesSystem::renderFrame()
{
    const auto& palette = ntscPalette();
    const auto& pixels = ppu_.pixels();
    for (int y = 0; y < Ppu::kHeight; ++y) {
        Pixel* row = frame_.row(y);
        const std::uint16_t* src = pixels.data() + y * Ppu::kWidth;
        for (int x = 0; x < Ppu::kWidth; ++x)
            row[x] = palette[src[x] & 0x1FF];
    }
}

// --- bus timing -----------------------------------------------------------------------

void NesSystem::tickPpu(int dots)
{
    for (int i = 0; i < dots; ++i) {
        nmiDelayed_ = ppu_.nmi();
        mapperIrqDelayed_ = mapper_->irq();
        ppu_.tick();
    }
}

// Everything that happens once per CPU cycle besides the PPU.
void NesSystem::clock()
{
    // An APU IRQ raised in this cycle reaches the CPU's interrupt polling one cycle later
    // than a $4015 read can see the flag (blargg cpu_interrupts 3-nmi_and_irq).
    const bool apuIrq = apu_.irq();
    apu_.tick();
    mapper_->cpuCycle();
    cpu_.setNmi(nmiDelayed_);
    cpu_.setIrq(apuIrq || mapperIrqDelayed_);
    mixAudio();
    ++cycles_;
}

std::uint8_t NesSystem::cpuRead(std::uint16_t address)
{
    // DMA only takes over the bus on read cycles: the CPU is halted until it finishes.
    if (oamDmaPending_)
        runOamDma();
    if (apu_.dmcRequest())
        runDmcDma();

    if (debug_.watchingMemory())
        debug_.memoryAccess(address, false);
    tickPpu(kPpuDotsBeforeRead);
    const std::uint8_t value = readMemory(address);
    tickPpu(3 - kPpuDotsBeforeRead);
    clock();
    return value;
}

void NesSystem::cpuWrite(std::uint16_t address, std::uint8_t value)
{
    if (debug_.watchingMemory())
        debug_.memoryAccess(address, true);
    tickPpu(kPpuDotsBeforeWrite);
    writeMemory(address, value);
    tickPpu(3 - kPpuDotsBeforeWrite);
    clock();
}

void NesSystem::runOamDma()
{
    oamDmaPending_ = false;
    // One halt cycle, one more to align to a "get" cycle, then 256 read/write pairs.
    tickPpu(3);
    clock();
    if (cycles_ & 1) {
        tickPpu(3);
        clock();
    }
    for (int i = 0; i < 256; ++i) {
        tickPpu(1);
        const std::uint8_t value = readMemory(static_cast<std::uint16_t>((oamDmaPage_ << 8) | i));
        tickPpu(2);
        clock();
        tickPpu(2);
        ppu_.writeRegister(0x2004, value);
        tickPpu(1);
        clock();
    }
}

void NesSystem::runDmcDma()
{
    // The sample fetch stalls the CPU for (usually) 4 cycles.
    for (int i = 0; i < 3; ++i) {
        tickPpu(3);
        clock();
    }
    tickPpu(1);
    const std::uint8_t value = readMemory(apu_.dmcAddress());
    tickPpu(2);
    clock();
    apu_.dmcFill(value);
}

// --- memory map -----------------------------------------------------------------------

std::uint8_t NesSystem::readMemory(std::uint16_t address)
{
    std::uint8_t value;
    if (address < 0x2000) {
        value = ram_[address & 0x7FF];
    } else if (address < 0x4000) {
        value = ppu_.readRegister(address);
    } else if (address == 0x4015) {
        value = apu_.readStatus(openBus_); // does not drive the open bus
        return value;
    } else if (address == 0x4016 || address == 0x4017) {
        value = static_cast<std::uint8_t>((openBus_ & 0xE0) | readController(address & 1));
    } else if (address < 0x4020) {
        value = openBus_;
    } else {
        value = mapper_->cpuRead(address, openBus_);
    }
    openBus_ = value;
    return value;
}

void NesSystem::writeMemory(std::uint16_t address, std::uint8_t value)
{
    openBus_ = value;
    if (address < 0x2000) {
        ram_[address & 0x7FF] = value;
    } else if (address < 0x4000) {
        ppu_.writeRegister(address, value);
    } else if (address == 0x4014) {
        oamDmaPage_ = value;
        oamDmaPending_ = true;
    } else if (address == 0x4016) {
        strobe_ = value & 1;
        if (strobe_)
            shift_ = buttons_;
    } else if (address < 0x4018) {
        apu_.writeRegister(address, value);
    } else if (address >= 0x4020) {
        mapper_->cpuWrite(address, value);
    }
}

std::uint8_t NesSystem::peek(std::uint16_t address)
{
    if (address < 0x2000)
        return ram_[address & 0x7FF];
    if (address >= 0x6000)
        return mapper_->cpuRead(address, openBus_);
    return openBus_;
}

std::uint8_t NesSystem::readController(int port)
{
    auto& shift = shift_[static_cast<std::size_t>(port)];
    if (strobe_)
        shift = buttons_[static_cast<std::size_t>(port)];
    const std::uint8_t bit = shift & 1;
    shift = static_cast<std::uint8_t>((shift >> 1) | 0x80); // official controllers return 1 after 8 reads
    return bit;
}

// --- audio ----------------------------------------------------------------------------

void NesSystem::mixAudio()
{
    audioSum_ += apu_.output();
    ++audioCount_;
    audioPhase_ += kSampleRate;
    if (audioPhase_ < kCpuClock)
        return;
    audioPhase_ -= kCpuClock;

    const float in = audioSum_ / static_cast<float>(audioCount_);
    audioSum_ = 0;
    audioCount_ = 0;

    // First-order high-pass at ~37 Hz, like the coupling capacitors in the console: removes
    // the DC offset of the DAC output.
    constexpr float kAlpha = 0.9952f;
    highPassOut_ = kAlpha * (highPassOut_ + in - highPassIn_);
    highPassIn_ = in;

    const float scaled = std::clamp(highPassOut_ * 40000.0f, -32768.0f, 32767.0f);
    audio_.push(static_cast<std::int16_t>(std::lround(scaled)));
}

// --- state ----------------------------------------------------------------------------

void NesSystem::saveState(StateWriter& out) const
{
    out.section("nes");
    cpu::Mos6502<CpuBus>::serialize(cpu_, out);
    Ppu::serialize(ppu_, out);
    Apu::serialize(apu_, out);
    mapper_->saveState(out);
    out.section("nes.bus");
    out.io(ram_);
    out.io(openBus_);
    out.io(cycles_);
    out.io(oamDmaPending_);
    out.io(oamDmaPage_);
    out.io(buttons_);
    out.io(shift_);
    out.io(strobe_);
    out.io(audioPhase_);
    out.io(audioSum_);
    out.io(audioCount_);
    out.io(highPassIn_);
    out.io(highPassOut_);
}

void NesSystem::loadState(StateReader& in)
{
    in.section("nes");
    cpu::Mos6502<CpuBus>::serialize(cpu_, in);
    Ppu::serialize(ppu_, in);
    Apu::serialize(apu_, in);
    mapper_->loadState(in);
    in.section("nes.bus");
    in.io(ram_);
    in.io(openBus_);
    in.io(cycles_);
    in.io(oamDmaPending_);
    in.io(oamDmaPage_);
    in.io(buttons_);
    in.io(shift_);
    in.io(strobe_);
    in.io(audioPhase_);
    in.io(audioSum_);
    in.io(audioCount_);
    in.io(highPassIn_);
    in.io(highPassOut_);
    audio_.clear();
    debug_.resetExecution();
    renderFrame();
}

std::span<std::uint8_t> NesSystem::batteryRam()
{
    return mapper_ ? mapper_->batteryRam() : std::span<std::uint8_t>{};
}

void registerSystem(SystemRegistry& registry)
{
    registry.add({
        .id = "nes",
        .name = "Nintendo Entertainment System",
        .extensions = {".nes"},
        .romOptional = false,
        .probe = [](std::span<const std::uint8_t> rom, std::string_view) {
            return hasINesHeader(rom) ? ProbeScore::Header : ProbeScore::No;
        },
        .create = [] { return std::make_unique<NesSystem>(); },
    });
}

} // namespace emu::systems::nes
