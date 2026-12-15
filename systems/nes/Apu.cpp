#include "Apu.h"

namespace emu::systems::nes {

namespace {

constexpr std::array<std::uint8_t, 32> kLengthTable = {10, 254, 20, 2,  40, 4,  80, 6,  160, 8,  60, 10, 14, 12, 26, 14,
                                                       12, 16,  24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};

constexpr std::array<std::uint8_t, 4> kDutyPatterns = {0b01000000, 0b01100000, 0b01111000, 0b10011111};

constexpr std::array<std::uint8_t, 32> kTriangleSequence = {15, 14, 13, 12, 11, 10, 9,  8,  7,  6,  5,  4,  3,  2,  1,  0,
                                                            0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15};

// NTSC, in CPU cycles.
constexpr std::array<std::uint16_t, 16> kNoisePeriods = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
constexpr std::array<std::uint16_t, 16> kDmcRates = {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54};

// Non-linear DAC mixing (NESdev Wiki "APU Mixer"), precomputed.
struct MixTables {
    std::array<float, 31> pulse{};
    std::array<float, 203> tnd{};
    MixTables()
    {
        for (std::size_t i = 1; i < pulse.size(); ++i)
            pulse[i] = static_cast<float>(95.52 / (8128.0 / static_cast<double>(i) + 100.0));
        for (std::size_t i = 1; i < tnd.size(); ++i)
            tnd[i] = static_cast<float>(163.67 / (24329.0 / static_cast<double>(i) + 100.0));
    }
};
const MixTables kMix;

} // namespace

void Apu::Envelope::clock()
{
    if (start) {
        start = false;
        decay = 15;
        divider = volume;
        return;
    }
    if (divider > 0) {
        --divider;
        return;
    }
    divider = volume;
    if (decay > 0)
        --decay;
    else if (loop)
        decay = 15;
}

int Apu::Pulse::sweepTarget(bool onesComplement) const
{
    const int change = period >> sweepShift;
    if (!sweepNegate)
        return period + change;
    return period - change - (onesComplement ? 1 : 0);
}

bool Apu::Pulse::muted(bool onesComplement) const
{
    return period < 8 || sweepTarget(onesComplement) > 0x7FF;
}

void Apu::reset(bool hard)
{
    if (hard) {
        pulse_ = {};
        triangle_ = {};
        noise_ = {};
        dmc_ = {};
        frameMode5_ = false;
        frameIrqInhibit_ = false;
        frameCycle_ = 0;
        oddCycle_ = false;
    }
    // Reset silences everything ($4015 = 0) and behaves as if $4017 was rewritten.
    for (auto& p : pulse_) {
        p.enabled = false;
        p.length = 0;
    }
    triangle_.enabled = false;
    triangle_.length = 0;
    noise_.enabled = false;
    noise_.length = 0;
    dmc_.bytesRemaining = 0;
    dmc_.irq = false;
    frameIrq_ = false;
    pendingFrameValue_ = static_cast<std::uint8_t>((frameMode5_ ? 0x80 : 0) | (frameIrqInhibit_ ? 0x40 : 0));
    frameResetDelay_ = 4;
}

void Apu::writeRegister(std::uint16_t address, std::uint8_t value)
{
    switch (address) {
    case 0x4000:
    case 0x4004: {
        Pulse& p = pulse_[(address >> 2) & 1];
        p.duty = value >> 6;
        p.lengthHalt = p.envelope.loop = value & 0x20;
        p.envelope.constant = value & 0x10;
        p.envelope.volume = value & 0x0F;
        break;
    }
    case 0x4001:
    case 0x4005: {
        Pulse& p = pulse_[(address >> 2) & 1];
        p.sweepEnabled = value & 0x80;
        p.sweepPeriod = (value >> 4) & 7;
        p.sweepNegate = value & 0x08;
        p.sweepShift = value & 7;
        p.sweepReload = true;
        break;
    }
    case 0x4002:
    case 0x4006: {
        Pulse& p = pulse_[(address >> 2) & 1];
        p.period = static_cast<std::uint16_t>((p.period & 0x700) | value);
        break;
    }
    case 0x4003:
    case 0x4007: {
        Pulse& p = pulse_[(address >> 2) & 1];
        p.period = static_cast<std::uint16_t>((p.period & 0x0FF) | ((value & 7) << 8));
        if (p.enabled)
            p.length = kLengthTable[value >> 3];
        p.step = 0;
        p.envelope.start = true;
        break;
    }
    case 0x4008:
        triangle_.control = value & 0x80;
        triangle_.linearReload = value & 0x7F;
        break;
    case 0x400A: triangle_.period = static_cast<std::uint16_t>((triangle_.period & 0x700) | value); break;
    case 0x400B:
        triangle_.period = static_cast<std::uint16_t>((triangle_.period & 0x0FF) | ((value & 7) << 8));
        if (triangle_.enabled)
            triangle_.length = kLengthTable[value >> 3];
        triangle_.linearReloadFlag = true;
        break;
    case 0x400C:
        noise_.lengthHalt = noise_.envelope.loop = value & 0x20;
        noise_.envelope.constant = value & 0x10;
        noise_.envelope.volume = value & 0x0F;
        break;
    case 0x400E:
        noise_.mode = value & 0x80;
        noise_.period = kNoisePeriods[value & 0x0F];
        break;
    case 0x400F:
        if (noise_.enabled)
            noise_.length = kLengthTable[value >> 3];
        noise_.envelope.start = true;
        break;
    case 0x4010:
        dmc_.irqEnabled = value & 0x80;
        dmc_.loop = value & 0x40;
        dmc_.rate = kDmcRates[value & 0x0F];
        if (!dmc_.irqEnabled)
            dmc_.irq = false;
        break;
    case 0x4011: dmc_.level = value & 0x7F; break;
    case 0x4012: dmc_.sampleAddress = static_cast<std::uint16_t>(0xC000 + value * 64); break;
    case 0x4013: dmc_.sampleLength = static_cast<std::uint16_t>(value * 16 + 1); break;
    case 0x4015:
        pulse_[0].enabled = value & 0x01;
        pulse_[1].enabled = value & 0x02;
        triangle_.enabled = value & 0x04;
        noise_.enabled = value & 0x08;
        for (auto& p : pulse_)
            if (!p.enabled)
                p.length = 0;
        if (!triangle_.enabled)
            triangle_.length = 0;
        if (!noise_.enabled)
            noise_.length = 0;
        if (!(value & 0x10))
            dmc_.bytesRemaining = 0;
        else if (dmc_.bytesRemaining == 0)
            startDmcSample();
        dmc_.irq = false;
        break;
    case 0x4017:
        pendingFrameValue_ = value;
        // The sequencer restarts 3 or 4 CPU cycles after the write, depending on whether the
        // write lands on an APU cycle (blargg's apu_test 4-jitter). The write happens before
        // this cycle's tick(), which already counts down once, and the restart cycle itself
        // is step 0, so the first counted step comes 3 or 4 cycles after the write.
        frameResetDelay_ = oddCycle_ ? 3 : 4;
        frameIrqInhibit_ = value & 0x40;
        if (frameIrqInhibit_)
            frameIrq_ = false;
        break;
    default: break;
    }
}

std::uint8_t Apu::readStatus(std::uint8_t openBus)
{
    std::uint8_t value = openBus & 0x20;
    if (pulse_[0].length > 0)
        value |= 0x01;
    if (pulse_[1].length > 0)
        value |= 0x02;
    if (triangle_.length > 0)
        value |= 0x04;
    if (noise_.length > 0)
        value |= 0x08;
    if (dmc_.bytesRemaining > 0)
        value |= 0x10;
    if (frameIrq_)
        value |= 0x40;
    if (dmc_.irq)
        value |= 0x80;
    frameIrq_ = false;
    return value;
}

void Apu::startDmcSample()
{
    dmc_.address = dmc_.sampleAddress;
    dmc_.bytesRemaining = dmc_.sampleLength;
}

void Apu::dmcFill(std::uint8_t value)
{
    dmc_.buffer = value;
    dmc_.bufferEmpty = false;
    dmc_.address = static_cast<std::uint16_t>(dmc_.address == 0xFFFF ? 0x8000 : dmc_.address + 1);
    if (--dmc_.bytesRemaining == 0) {
        if (dmc_.loop)
            startDmcSample();
        else if (dmc_.irqEnabled)
            dmc_.irq = true;
    }
}

void Apu::quarterFrame()
{
    pulse_[0].envelope.clock();
    pulse_[1].envelope.clock();
    noise_.envelope.clock();
    if (triangle_.linearReloadFlag)
        triangle_.linearCounter = triangle_.linearReload;
    else if (triangle_.linearCounter > 0)
        --triangle_.linearCounter;
    if (!triangle_.control)
        triangle_.linearReloadFlag = false;
}

void Apu::clockPulseSweep(Pulse& p, bool onesComplement)
{
    if (p.sweepDivider == 0 && p.sweepEnabled && p.sweepShift > 0 && !p.muted(onesComplement))
        p.period = static_cast<std::uint16_t>(p.sweepTarget(onesComplement));
    if (p.sweepDivider == 0 || p.sweepReload) {
        p.sweepDivider = p.sweepPeriod;
        p.sweepReload = false;
    } else {
        --p.sweepDivider;
    }
}

void Apu::halfFrame()
{
    for (auto& p : pulse_)
        if (!p.lengthHalt && p.length > 0)
            --p.length;
    if (!triangle_.control && triangle_.length > 0)
        --triangle_.length;
    if (!noise_.lengthHalt && noise_.length > 0)
        --noise_.length;
    clockPulseSweep(pulse_[0], true); // pulse 1 negates with ones' complement
    clockPulseSweep(pulse_[1], false);
}

void Apu::clockFrameCounter()
{
    if (frameResetDelay_ > 0 && --frameResetDelay_ == 0) {
        frameMode5_ = pendingFrameValue_ & 0x80;
        frameCycle_ = 0;
        if (frameMode5_) {
            quarterFrame();
            halfFrame();
        }
        return; // this cycle is step 0 of the new sequence
    }

    ++frameCycle_;
    if (frameMode5_) {
        switch (frameCycle_) {
        case 7457: quarterFrame(); break;
        case 14913: quarterFrame(); halfFrame(); break;
        case 22371: quarterFrame(); break;
        case 37281: quarterFrame(); halfFrame(); break;
        case 37282: frameCycle_ = 0; break;
        default: break;
        }
    } else {
        switch (frameCycle_) {
        case 7457: quarterFrame(); break;
        case 14913: quarterFrame(); halfFrame(); break;
        case 22371: quarterFrame(); break;
        case 29828:
            if (!frameIrqInhibit_)
                frameIrq_ = true;
            break;
        case 29829:
            quarterFrame();
            halfFrame();
            if (!frameIrqInhibit_)
                frameIrq_ = true;
            break;
        case 29830:
            if (!frameIrqInhibit_)
                frameIrq_ = true;
            frameCycle_ = 0;
            break;
        default: break;
        }
    }
}

void Apu::tick()
{
    clockFrameCounter();

    // Pulse and noise timers run at half the CPU clock (one "APU cycle" per two CPU cycles);
    // the noise period table is already in CPU cycles.
    if (oddCycle_) {
        for (auto& p : pulse_) {
            if (p.timer == 0) {
                p.timer = p.period;
                p.step = (p.step + 1) & 7;
            } else {
                --p.timer;
            }
        }
    }
    if (noise_.timer == 0) {
        noise_.timer = static_cast<std::uint16_t>(noise_.period - 1);
        const int feedback = (noise_.shift ^ (noise_.shift >> (noise_.mode ? 6 : 1))) & 1;
        noise_.shift = static_cast<std::uint16_t>((noise_.shift >> 1) | (feedback << 14));
    } else {
        --noise_.timer;
    }

    // The triangle timer runs at the CPU clock and only advances while both counters are
    // non-zero (it then holds its current output level).
    if (triangle_.timer == 0) {
        triangle_.timer = triangle_.period;
        if (triangle_.length > 0 && triangle_.linearCounter > 0)
            triangle_.step = (triangle_.step + 1) & 31;
    } else {
        --triangle_.timer;
    }

    if (dmc_.timer == 0 || --dmc_.timer == 0) {
        dmc_.timer = dmc_.rate;
        if (!dmc_.silence) {
            if (dmc_.shift & 1) {
                if (dmc_.level <= 125)
                    dmc_.level = static_cast<std::uint8_t>(dmc_.level + 2);
            } else if (dmc_.level >= 2) {
                dmc_.level = static_cast<std::uint8_t>(dmc_.level - 2);
            }
        }
        dmc_.shift >>= 1;
        if (--dmc_.bitsRemaining == 0) {
            dmc_.bitsRemaining = 8;
            dmc_.silence = dmc_.bufferEmpty;
            if (!dmc_.bufferEmpty) {
                dmc_.shift = dmc_.buffer;
                dmc_.bufferEmpty = true;
            }
        }
    }

    oddCycle_ = !oddCycle_;
}

float Apu::output() const
{
    int pulseSum = 0;
    for (const auto& p : pulse_) {
        const bool high = (kDutyPatterns[p.duty] >> (7 - p.step)) & 1;
        if (p.length > 0 && high && !p.muted(&p == &pulse_[0]))
            pulseSum += p.envelope.output();
    }

    // Ultrasonic triangle periods are not audible on hardware either; they just pop.
    const int t = triangle_.period >= 2 ? kTriangleSequence[triangle_.step] : 7;
    const int n = (noise_.length > 0 && !(noise_.shift & 1)) ? noise_.envelope.output() : 0;
    const int tnd = 3 * t + 2 * n + dmc_.level;
    return kMix.pulse[static_cast<std::size_t>(pulseSum)] + kMix.tnd[static_cast<std::size_t>(tnd)];
}

} // namespace emu::systems::nes
