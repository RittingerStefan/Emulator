#include "Machine.h"

#include <algorithm>

namespace emu::systems::chip8 {

namespace {

constexpr std::array<std::uint8_t, 80> kFont = {
    0xF0, 0x90, 0x90, 0x90, 0xF0, // 0
    0x20, 0x60, 0x20, 0x20, 0x70, // 1
    0xF0, 0x10, 0xF0, 0x80, 0xF0, // 2
    0xF0, 0x10, 0xF0, 0x10, 0xF0, // 3
    0x90, 0x90, 0xF0, 0x10, 0x10, // 4
    0xF0, 0x80, 0xF0, 0x10, 0xF0, // 5
    0xF0, 0x80, 0xF0, 0x90, 0xF0, // 6
    0xF0, 0x10, 0x20, 0x40, 0x40, // 7
    0xF0, 0x90, 0xF0, 0x90, 0xF0, // 8
    0xF0, 0x90, 0xF0, 0x10, 0xF0, // 9
    0xF0, 0x90, 0xF0, 0x90, 0x90, // A
    0xE0, 0x90, 0xE0, 0x90, 0xE0, // B
    0xF0, 0x80, 0x80, 0x80, 0xF0, // C
    0xE0, 0x90, 0x90, 0x90, 0xE0, // D
    0xF0, 0x80, 0xF0, 0x80, 0xF0, // E
    0xF0, 0x80, 0xF0, 0x80, 0x80, // F
};

// SplitMix64 step, used to turn an arbitrary seed into a well-mixed non-zero RNG state.
std::uint64_t splitmix64(std::uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

} // namespace

bool Machine::reset(std::span<const std::uint8_t> program, std::uint64_t seed)
{
    if (program.size() > kMaxProgramSize)
        return false;

    memory.fill(0);
    std::copy(kFont.begin(), kFont.end(), memory.begin() + kFontStart);
    std::copy(program.begin(), program.end(), memory.begin() + kProgramStart);

    v.fill(0);
    stack.fill(0);
    display.fill(0);
    i = 0;
    pc = kProgramStart;
    sp = 0;
    delayTimer = 0;
    soundTimer = 0;
    keys_ = 0;
    waitingForKey_ = false;
    waitRegister_ = 0;
    waitKey_ = -1;
    rng_ = static_cast<std::uint32_t>(splitmix64(seed)) | 1u; // xorshift state must be non-zero
    return true;
}

void Machine::tickTimers()
{
    if (delayTimer > 0)
        --delayTimer;
    if (soundTimer > 0)
        --soundTimer;
}

std::uint8_t Machine::random()
{
    // xorshift32
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<std::uint8_t>(rng_ >> 24);
}

void Machine::stepKeyWait()
{
    // FX0A on the COSMAC VIP completes when a key is pressed *and released*.
    if (waitKey_ < 0) {
        for (std::uint8_t k = 0; k < 16; ++k) {
            if (keyDown(k)) {
                waitKey_ = static_cast<std::int8_t>(k);
                break;
            }
        }
    } else if (!keyDown(static_cast<std::uint8_t>(waitKey_))) {
        v[waitRegister_] = static_cast<std::uint8_t>(waitKey_);
        waitingForKey_ = false;
        waitKey_ = -1;
    }
}

void Machine::draw(std::uint8_t xReg, std::uint8_t yReg, std::uint8_t rows)
{
    // The starting position always wraps; only the parts that run off the edge are clipped.
    const int x0 = v[xReg] % kWidth;
    const int y0 = v[yReg] % kHeight;
    std::uint8_t collision = 0;

    for (int row = 0; row < rows; ++row) {
        int y = y0 + row;
        if (y >= kHeight) {
            if (quirks.clipping)
                break;
            y %= kHeight;
        }
        const std::uint8_t bits = read(static_cast<std::uint32_t>(i + row));
        for (int bit = 0; bit < 8; ++bit) {
            if (!(bits & (0x80 >> bit)))
                continue;
            int x = x0 + bit;
            if (x >= kWidth) {
                if (quirks.clipping)
                    break;
                x %= kWidth;
            }
            std::uint8_t& px = display[static_cast<std::size_t>(y * kWidth + x)];
            collision = static_cast<std::uint8_t>(collision | px);
            px = static_cast<std::uint8_t>(px ^ 1u);
        }
    }
    v[0xF] = collision;
}

Machine::StepResult Machine::step()
{
    if (waitingForKey_) {
        stepKeyWait();
        return StepResult::Continue;
    }

    const std::uint16_t op = static_cast<std::uint16_t>((read(pc) << 8) | read(pc + 1u));
    pc = static_cast<std::uint16_t>((pc + 2) & 0xFFF);

    const std::uint8_t x = (op >> 8) & 0xF;
    const std::uint8_t y = (op >> 4) & 0xF;
    const std::uint8_t n = op & 0xF;
    const std::uint8_t nn = op & 0xFF;
    const std::uint16_t nnn = op & 0xFFF;
    auto skipIf = [&](bool condition) {
        if (condition)
            pc = static_cast<std::uint16_t>((pc + 2) & 0xFFF);
    };

    switch (op >> 12) {
    case 0x0:
        if (op == 0x00E0) {
            display.fill(0);
        } else if (op == 0x00EE) {
            sp = static_cast<std::uint8_t>((sp - 1) & 0xF);
            pc = stack[sp];
        }
        // 0NNN (call native COSMAC code) is not supported and ignored.
        break;
    case 0x1:
        pc = nnn;
        break;
    case 0x2:
        stack[sp] = pc;
        sp = static_cast<std::uint8_t>((sp + 1) & 0xF);
        pc = nnn;
        break;
    case 0x3:
        skipIf(v[x] == nn);
        break;
    case 0x4:
        skipIf(v[x] != nn);
        break;
    case 0x5:
        if (n == 0)
            skipIf(v[x] == v[y]);
        break;
    case 0x6:
        v[x] = nn;
        break;
    case 0x7:
        v[x] = static_cast<std::uint8_t>(v[x] + nn);
        break;
    case 0x8: {
        // The flag is written last, so when X is F the flag wins over the result.
        std::uint8_t flag = v[0xF];
        switch (n) {
        case 0x0: v[x] = v[y]; return StepResult::Continue;
        case 0x1: v[x] = static_cast<std::uint8_t>(v[x] | v[y]); if (quirks.vfReset) v[0xF] = 0; return StepResult::Continue;
        case 0x2: v[x] = static_cast<std::uint8_t>(v[x] & v[y]); if (quirks.vfReset) v[0xF] = 0; return StepResult::Continue;
        case 0x3: v[x] = static_cast<std::uint8_t>(v[x] ^ v[y]); if (quirks.vfReset) v[0xF] = 0; return StepResult::Continue;
        case 0x4: {
            const unsigned sum = unsigned(v[x]) + v[y];
            v[x] = static_cast<std::uint8_t>(sum);
            flag = sum > 0xFF ? 1 : 0;
            break;
        }
        case 0x5:
            flag = v[x] >= v[y] ? 1 : 0;
            v[x] = static_cast<std::uint8_t>(v[x] - v[y]);
            break;
        case 0x6: {
            const std::uint8_t src = quirks.shiftVx ? v[x] : v[y];
            flag = static_cast<std::uint8_t>(src & 1u);
            v[x] = static_cast<std::uint8_t>(src >> 1);
            break;
        }
        case 0x7:
            flag = v[y] >= v[x] ? 1 : 0;
            v[x] = static_cast<std::uint8_t>(v[y] - v[x]);
            break;
        case 0xE: {
            const std::uint8_t src = quirks.shiftVx ? v[x] : v[y];
            flag = static_cast<std::uint8_t>(src >> 7);
            v[x] = static_cast<std::uint8_t>(src << 1);
            break;
        }
        default:
            return StepResult::Continue; // undefined 8XYN
        }
        v[0xF] = flag;
        break;
    }
    case 0x9:
        if (n == 0)
            skipIf(v[x] != v[y]);
        break;
    case 0xA:
        i = nnn;
        break;
    case 0xB:
        pc = static_cast<std::uint16_t>((nnn + v[quirks.jumpVx ? x : 0]) & 0xFFF);
        break;
    case 0xC:
        v[x] = static_cast<std::uint8_t>(random() & nn);
        break;
    case 0xD:
        draw(x, y, n);
        if (quirks.displayWait)
            return StepResult::EndFrame;
        break;
    case 0xE:
        if (nn == 0x9E)
            skipIf(keyDown(v[x]));
        else if (nn == 0xA1)
            skipIf(!keyDown(v[x]));
        break;
    case 0xF:
        switch (nn) {
        case 0x07: v[x] = delayTimer; break;
        case 0x0A:
            waitingForKey_ = true;
            waitRegister_ = x;
            waitKey_ = -1;
            break;
        case 0x15: delayTimer = v[x]; break;
        case 0x18: soundTimer = v[x]; break;
        case 0x1E: i = static_cast<std::uint16_t>(i + v[x]); break; // VF unaffected
        case 0x29: i = static_cast<std::uint16_t>(kFontStart + (v[x] & 0xF) * 5); break;
        case 0x33:
            write(i, static_cast<std::uint8_t>(v[x] / 100));
            write(i + 1u, static_cast<std::uint8_t>((v[x] / 10) % 10));
            write(i + 2u, static_cast<std::uint8_t>(v[x] % 10));
            break;
        case 0x55:
            for (std::uint8_t r = 0; r <= x; ++r)
                write(static_cast<std::uint32_t>(i + r), v[r]);
            if (quirks.memoryIncrement)
                i = static_cast<std::uint16_t>(i + x + 1);
            break;
        case 0x65:
            for (std::uint8_t r = 0; r <= x; ++r)
                v[r] = read(static_cast<std::uint32_t>(i + r));
            if (quirks.memoryIncrement)
                i = static_cast<std::uint16_t>(i + x + 1);
            break;
        default:
            break;
        }
        break;
    }
    return StepResult::Continue;
}

} // namespace emu::systems::chip8
