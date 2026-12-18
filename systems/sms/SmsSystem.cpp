#include "SmsSystem.h"

#include "emu/SystemRegistry.h"

#include <algorithm>

namespace emu::systems::sms {

namespace {

constexpr std::size_t kBankSize = 0x4000;
constexpr std::size_t kConsoleLimit = 1 << 16;

// "TMR SEGA" header, at $7FF0 (or $3FF0 / $1FF0 in small ROMs). Returns the offset or -1.
long headerOffset(std::span<const std::uint8_t> rom)
{
    static constexpr std::uint8_t kMagic[] = {'T', 'M', 'R', ' ', 'S', 'E', 'G', 'A'};
    for (const long offset : {0x7FF0L, 0x3FF0L, 0x1FF0L}) {
        if (rom.size() >= static_cast<std::size_t>(offset) + 16 &&
            std::equal(std::begin(kMagic), std::end(kMagic), rom.begin() + offset))
            return offset;
    }
    return -1;
}

// Region code from the header: 3/4 = Master System (Japan / export), 5-7 = Game Gear.
int headerRegion(std::span<const std::uint8_t> rom)
{
    const long offset = headerOffset(rom);
    return offset < 0 ? -1 : rom[static_cast<std::size_t>(offset + 15)] >> 4;
}

// Codemasters cartridges have their own header at $7FE0 with a checksum and its complement.
bool isCodemasters(std::span<const std::uint8_t> rom)
{
    if (rom.size() < 0x10000)
        return false;
    const unsigned checksum = rom[0x7FE6] | (rom[0x7FE7] << 8);
    const unsigned inverse = rom[0x7FE8] | (rom[0x7FE9] << 8);
    return checksum != 0 && ((checksum + inverse) & 0xFFFF) == 0;
}

std::span<const std::uint8_t> stripCopierHeader(std::span<const std::uint8_t> rom)
{
    // Some dumps carry a 512-byte header from the copier device that made them.
    if (rom.size() % kBankSize == 512)
        return rom.subspan(512);
    return rom;
}

} // namespace

std::uint8_t Z80Bus::read(std::uint16_t address)
{
    if (sms->debug_.watchingMemory())
        sms->debug_.memoryAccess(address, false);
    return sms->readMemory(address);
}

void Z80Bus::write(std::uint16_t address, std::uint8_t value)
{
    if (sms->debug_.watchingMemory())
        sms->debug_.memoryAccess(address, true);
    sms->writeMemory(address, value);
}

std::uint8_t Z80Bus::in(std::uint16_t port) { return sms->readPort(static_cast<std::uint8_t>(port)); }
void Z80Bus::out(std::uint16_t port, std::uint8_t value) { sms->writePort(static_cast<std::uint8_t>(port), value); }

SmsSystem::SmsSystem(Model model) : model_(model)
{
    const bool gg = model == Model::GameGear;
    const bool sg = model == Model::Sg1000;
    info_.id = gg ? "gg" : sg ? "sg" : "sms";
    if (gg)
        info_.video = {160, 144, kFps, 1.0};
    else
        info_.video = {Vdp::kWidth, sg ? 192 : Vdp::kMaxHeight, kFps, 8.0 / 7.0};
    info_.audio = {kSampleRate, gg ? 2 : 1};
    info_.input.ports = gg ? 1 : 2;
    info_.input.buttons = {
        {"Up", StandardButton::Up, {}},       {"Down", StandardButton::Down, {}},
        {"Left", StandardButton::Left, {}},   {"Right", StandardButton::Right, {}},
        {"1", StandardButton::B, {}},         {"2", StandardButton::A, {}},
        {gg ? "Start" : "Pause", StandardButton::Start, {}},
    };
    if (model == Model::MasterSystem)
        info_.input.buttons.push_back({"Reset", StandardButton::Select, {}});
    if (!sg) // SG-1000 games do not check the region
        info_.options = {{"region", "Region",
                          "Export consoles (Americas, Europe) or Japanese ones. Some games change language "
                          "or refuse to run on the wrong one.",
                          {"Export", "Japan"}, 0}};
    info_.stateVersion = 1;
    vdp_.setChip(gg ? Vdp::Chip::GameGear : sg ? Vdp::Chip::Tms9918 : Vdp::Chip::Sms);
    psg_.setConfig({kCpuClock, kSampleRate, gg});
}

LoadResult SmsSystem::loadRom(std::span<const std::uint8_t> data, const LoadOptions&)
{
    const auto rom = stripCopierHeader(data);
    if (rom.empty())
        return LoadResult::failure("empty ROM");
    if (rom.size() > 4u * 1024 * 1024)
        return LoadResult::failure("ROM too large for a Sega mapper (more than 4 MB)");
    romBanks_ = (rom.size() + kBankSize - 1) / kBankSize;
    rom_.assign(romBanks_ * kBankSize, 0xFF);
    std::copy(rom.begin(), rom.end(), rom_.begin());
    if (sg1000())
        mapper_ = rom.size() > 0xC000 ? Mapper::Sega : Mapper::None; // larger ones are late, mapped carts
    else
        mapper_ = isCodemasters(rom) ? Mapper::Codemasters : Mapper::Sega;
    std::fill(cartRam_.begin(), cartRam_.end(), std::uint8_t{0});
    loaded_ = true;
    debugger_.cartridgeChanged();
    reset(true);
    return LoadResult::success();
}

void SmsSystem::resetMapper()
{
    banks_ = mapper_ == Mapper::Codemasters ? std::array<std::uint8_t, 3>{0, 1, 0} : std::array<std::uint8_t, 3>{0, 1, 2};
    ramControl_ = 0;
}

void SmsSystem::reset(bool hard)
{
    if (!loaded_)
        return;
    if (hard) {
        ram_.fill(0);
        vdp_.reset();
        psg_.reset();
        memControl_ = 0xAB;
        ioControl_ = 0xFF;
        cpu_.cycles = 0;
        lineStart_ = 0;
        psgCycle_ = 0;
        line_ = 0;
        lineStarted_ = false;
        console_.clear();
        cpu_.powerOn();
    } else {
        cpu_.reset();
    }
    resetMapper();
    if (!sg1000())
        cpu_.sp = 0xDFF0; // where the SMS BIOS leaves the stack
    audio_.clear();
    debug_.resetExecution();
}

int SmsSystem::getOption(std::string_view id) const
{
    return id == "region" && !sg1000() ? (japan_ ? 1 : 0) : -1;
}

void SmsSystem::setOption(std::string_view id, int choice)
{
    if (id == "region" && !sg1000() && (choice == 0 || choice == 1))
        japan_ = choice == 1;
}

void SmsSystem::setInput(int port, const InputState& state)
{
    if (port < 0 || port >= info_.input.ports)
        return;
    std::uint64_t b = state.buttons;
    // A real d-pad cannot press opposite directions.
    if ((b & (1u << Up)) && (b & (1u << Down)))
        b &= ~std::uint64_t{(1u << Up) | (1u << Down)};
    if ((b & (1u << Left)) && (b & (1u << Right)))
        b &= ~std::uint64_t{(1u << Left) | (1u << Right)};
    buttons_[static_cast<std::size_t>(port)] = b;
    // The Master System's and SG-1000's Pause buttons are wired to the Z80's NMI input.
    if (!gameGear()) {
        const bool pause = ((buttons_[0] | buttons_[1]) >> Pause) & 1;
        cpu_.setNmi(pause);
    }
}

// --- frame loop -----------------------------------------------------------------------

void SmsSystem::runFrame()
{
    if (!loaded_)
        return;
    for (;;) {
        if (!lineStarted_) {
            vdp_.beginLine(line_);
            lineStarted_ = true;
        }
        const std::uint64_t lineEnd = lineStart_ + Vdp::kCyclesPerLine;
        while (cpu_.cycles < lineEnd) {
            cpu_.setInt(vdp_.irq());
            // Breakpoints apply to instructions, not to interrupt entry sequences.
            if (debug_.active() && !cpu_.interruptPending() && debug_.shouldStop(cpu_.pc))
                return;
            if (cpu_.halted && !cpu_.interruptPending()) {
                // Nothing can happen before the next line: skip the idle M1 cycles in bulk.
                const std::uint64_t idle = (lineEnd - cpu_.cycles + 3) / 4;
                cpu_.cycles += idle * 4;
                cpu_.r = static_cast<std::uint8_t>((cpu_.r & 0x80) | ((cpu_.r + idle) & 0x7F));
                continue;
            }
            cpu_.step();
        }
        if (endLineIfDue())
            return;
    }
}

bool SmsSystem::endLineIfDue()
{
    if (cpu_.cycles < lineStart_ + Vdp::kCyclesPerLine)
        return false;
    lineStarted_ = false;
    lineStart_ += Vdp::kCyclesPerLine;
    if (++line_ < Vdp::kLinesPerFrame)
        return false;
    line_ = 0;
    runPsg();
    return true;
}

void SmsSystem::runPsg()
{
    psg_.run(cpu_.cycles - psgCycle_, audio_);
    psgCycle_ = cpu_.cycles;
}

// --- memory ---------------------------------------------------------------------------

std::uint8_t SmsSystem::readMemory(std::uint16_t address) const
{
    if (address >= 0xC000)
        return ram_[address & ramMask()];
    if (address >= 0x8000 && sgCartRam())
        return cartRam_[address & 0x1FFF];
    if (address < 0x0400 && mapper_ == Mapper::Sega)
        return rom_[address]; // the first 1 KB never changes (interrupt vectors)
    const int slot = address >> 14;
    if (slot == 2 && mapper_ == Mapper::Sega && (ramControl_ & 0x08))
        return cartRam_[((ramControl_ & 0x04) ? 0x4000u : 0u) + (address & 0x3FFFu)];
    const std::size_t bank = banks_[static_cast<std::size_t>(slot)] % romBanks_;
    return rom_[bank * kBankSize + (address & 0x3FFF)];
}

std::uint8_t SmsSystem::peek(std::uint16_t address) const { return loaded_ ? readMemory(address) : 0xFF; }

void SmsSystem::writeMemory(std::uint16_t address, std::uint8_t value)
{
    if (address >= 0xC000) {
        ram_[address & ramMask()] = value;
        if (address >= 0xFFFC && mapper_ == Mapper::Sega)
            writeMapper(address & 3, value);
        return;
    }
    if (mapper_ == Mapper::None) {
        if (address >= 0x8000 && sgCartRam())
            cartRam_[address & 0x1FFF] = value;
        return;
    }
    if (mapper_ == Mapper::Codemasters) {
        if ((address & 0x3FFF) == 0)
            banks_[static_cast<std::size_t>(address >> 14)] = value;
        return;
    }
    if (address >= 0x8000 && (ramControl_ & 0x08))
        cartRam_[((ramControl_ & 0x04) ? 0x4000u : 0u) + (address & 0x3FFFu)] = value;
}

void SmsSystem::writeMapper(int index, std::uint8_t value)
{
    if (index == 0)
        ramControl_ = value; // bit 3: cartridge RAM in slot 2, bit 2: which 16 KB bank
    else
        banks_[static_cast<std::size_t>(index - 1)] = value;
}

// --- I/O ports ------------------------------------------------------------------------
// The SMS decodes only A7, A6 and A0, so every port is mirrored many times.

std::uint8_t SmsSystem::readPort(std::uint8_t port)
{
    if (gameGear() && port < 0x07) {
        switch (port) {
        case 0x00: // bit 7: Start (0 = pressed), bit 6: export console
            return static_cast<std::uint8_t>(((buttons_[0] >> Pause) & 1 ? 0x00 : 0x80) | (japan_ ? 0x00 : 0x40));
        case 0x01: return 0x7F; // link port (unused)
        case 0x02: return 0xFF;
        case 0x03: return 0x00;
        case 0x04: return 0xFF;
        case 0x05: return 0x00;
        default: return 0xFF;
        }
    }
    switch (port & 0xC1) {
    case 0x40: return sg1000() ? 0xFF : vdp_.vCounter(); // the TMS9918A has no counters
    case 0x41: return sg1000() ? 0xFF : vdp_.hCounter();
    case 0x80: return vdp_.readData();
    case 0x81: return vdp_.readControl();
    case 0xC0: return portA();
    case 0xC1: return portB();
    default: return 0xFF;
    }
}

void SmsSystem::writePort(std::uint8_t port, std::uint8_t value)
{
    if (port == 0xFD) { // SDSC debug console: ignored by the hardware (mirror of $C1)
        if (console_.size() < kConsoleLimit && (value == '\n' || (value >= 0x20 && value < 0x7F)))
            console_ += static_cast<char>(value);
        return;
    }
    if (gameGear() && port < 0x07) {
        if (port == 0x06) {
            runPsg();
            psg_.writeStereo(value);
        }
        return;
    }
    switch (port & 0xC1) {
    case 0x00:
        if (!sg1000()) // the SG-1000 has no memory or I/O control port
            memControl_ = value;
        break;
    case 0x01: {
        if (sg1000())
            break;
        // A change of either TH line latches the H counter (used by the light gun).
        const bool before0 = thLevel(0), before1 = thLevel(1);
        ioControl_ = value;
        if (thLevel(0) != before0 || thLevel(1) != before1)
            vdp_.latchHCounter(lineCycle());
        break;
    }
    case 0x40:
    case 0x41:
        runPsg();
        psg_.write(value);
        break;
    case 0x80: vdp_.writeData(value); break;
    case 0x81: vdp_.writeControl(value); break;
    default: break;
    }
}

// TH pin of a controller port as the CPU reads it. Port $3F can turn it into an output; export
// consoles read back the level written, Japanese ones the opposite (games use this to detect
// the region).
bool SmsSystem::thLevel(int player) const
{
    const int dirBit = player == 0 ? 0x02 : 0x08;
    const int levelBit = player == 0 ? 0x20 : 0x80;
    if (ioControl_ & dirBit)
        return true; // input, pulled high
    const bool level = ioControl_ & levelBit;
    return japan_ ? !level : level;
}

std::uint8_t SmsSystem::portA() const
{
    const auto pressed = [&](int player, int button) { return (buttons_[static_cast<std::size_t>(player)] >> button) & 1; };
    std::uint8_t v = 0xFF;
    const int bits[6] = {Up, Down, Left, Right, Button1, Button2};
    for (int i = 0; i < 6; ++i)
        if (pressed(0, bits[i]))
            v &= static_cast<std::uint8_t>(~(1 << i));
    if (pressed(1, Up))
        v &= 0xBF;
    if (pressed(1, Down))
        v &= 0x7F;
    return v;
}

std::uint8_t SmsSystem::portB() const
{
    const auto pressed = [&](int player, int button) { return (buttons_[static_cast<std::size_t>(player)] >> button) & 1; };
    std::uint8_t v = 0xFF;
    const int bits[4] = {Left, Right, Button1, Button2};
    for (int i = 0; i < 4; ++i)
        if (pressed(1, bits[i]))
            v &= static_cast<std::uint8_t>(~(1 << i));
    if (model_ == Model::MasterSystem && (pressed(0, Reset) || pressed(1, Reset)))
        v &= 0xEF;
    if (!thLevel(0))
        v &= 0xBF;
    if (!thLevel(1))
        v &= 0x7F;
    return v;
}

// --- state ----------------------------------------------------------------------------

void SmsSystem::saveState(StateWriter& out) const
{
    out.section("sms");
    cpu::Z80<Z80Bus>::serialize(cpu_, out);
    Vdp::serialize(vdp_, out);
    sound::Sn76489::serialize(psg_, out);
    out.section("sms.bus");
    out.io(ram_);
    out.io(cartRam_);
    out.io(banks_);
    out.io(ramControl_);
    out.io(memControl_);
    out.io(ioControl_);
    out.io(japan_);
    out.io(buttons_);
    out.io(lineStart_);
    out.io(line_);
    out.io(lineStarted_);
    out.io(psgCycle_);
}

void SmsSystem::loadState(StateReader& in)
{
    in.section("sms");
    cpu::Z80<Z80Bus>::serialize(cpu_, in);
    Vdp::serialize(vdp_, in);
    sound::Sn76489::serialize(psg_, in);
    in.section("sms.bus");
    in.io(ram_);
    in.io(cartRam_);
    if (cartRam_.size() != kCartRamSize)
        throw StateError("save state: cartridge RAM has the wrong size");
    in.io(banks_);
    in.io(ramControl_);
    in.io(memControl_);
    in.io(ioControl_);
    in.io(japan_);
    in.io(buttons_);
    in.io(lineStart_);
    in.io(line_);
    in.io(lineStarted_);
    in.io(psgCycle_);
    if (line_ < 0 || line_ >= Vdp::kLinesPerFrame || psgCycle_ > cpu_.cycles)
        throw StateError("save state: inconsistent SMS timing state");
    audio_.clear();
    debug_.resetExecution();
}

// --- registration ---------------------------------------------------------------------

void registerSystem(SystemRegistry& registry)
{
    registry.add({
        .id = "sms",
        .name = "Sega Master System",
        .extensions = {".sms"},
        .romOptional = false,
        .probe = [](std::span<const std::uint8_t> rom, std::string_view extension) {
            if (extension == ".gg" || extension == ".sg")
                return ProbeScore::No;
            const int region = headerRegion(stripCopierHeader(rom));
            if (region == 3 || region == 4)
                return ProbeScore::Header;
            return extension == ".sms" ? ProbeScore::Extension : ProbeScore::No;
        },
        .create = [] { return std::make_unique<SmsSystem>(SmsSystem::Model::MasterSystem); },
    });
    registry.add({
        .id = "gg",
        .name = "Sega Game Gear",
        .extensions = {".gg"},
        .romOptional = false,
        .probe = [](std::span<const std::uint8_t> rom, std::string_view extension) {
            // Game Gear games in Master System mode carry an SMS header, so the extension wins.
            if (extension == ".gg")
                return ProbeScore::Header;
            const int region = headerRegion(stripCopierHeader(rom));
            return region >= 5 && region <= 7 ? ProbeScore::Header : ProbeScore::No;
        },
        .create = [] { return std::make_unique<SmsSystem>(SmsSystem::Model::GameGear); },
    });
    registry.add({
        .id = "sg",
        .name = "Sega SG-1000",
        .extensions = {".sg"},
        .romOptional = false,
        // SG-1000 cartridges have no header: only the extension tells them apart.
        .probe = [](std::span<const std::uint8_t>, std::string_view extension) {
            return extension == ".sg" ? ProbeScore::Extension : ProbeScore::No;
        },
        .create = [] { return std::make_unique<SmsSystem>(SmsSystem::Model::Sg1000); },
    });
}

} // namespace emu::systems::sms
