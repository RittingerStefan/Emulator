#include "emu/Rewind.h"

#include <algorithm>
#include <stdexcept>

namespace emu {

namespace {

void putVarint(std::vector<std::uint8_t>& out, std::size_t value)
{
    while (value >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(value | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

std::size_t getVarint(const std::vector<std::uint8_t>& in, std::size_t& pos)
{
    std::size_t value = 0;
    for (int shift = 0;; shift += 7) {
        const std::uint8_t b = in.at(pos++);
        value |= static_cast<std::size_t>(b & 0x7F) << shift;
        if (!(b & 0x80))
            return value;
    }
}

} // namespace

// Encoding: a sequence of (zero-run length, literal length, literal bytes) records covering
// max(older, newer) bytes of `older XOR newer`, where the shorter state counts as zero-padded.
RewindBuffer::Delta RewindBuffer::encode(std::span<const std::uint8_t> older, std::span<const std::uint8_t> newer)
{
    const std::size_t n = std::max(older.size(), newer.size());
    const auto x = [&](std::size_t i) -> std::uint8_t {
        const std::uint8_t a = i < older.size() ? older[i] : 0;
        const std::uint8_t b = i < newer.size() ? newer[i] : 0;
        return static_cast<std::uint8_t>(a ^ b);
    };

    Delta delta;
    delta.size = static_cast<std::uint32_t>(older.size());
    std::size_t i = 0;
    while (i < n) {
        const std::size_t zeroStart = i;
        while (i < n && x(i) == 0)
            ++i;
        if (i == n)
            break; // trailing zeros are implicit
        const std::size_t literalStart = i;
        // A literal ends at the first run of 4+ zero bytes (shorter runs cost more to encode
        // as a separate record than to keep).
        while (i < n) {
            if (x(i) == 0) {
                std::size_t j = i;
                while (j < n && j - i < 4 && x(j) == 0)
                    ++j;
                if (j - i >= 4 || j == n)
                    break;
                i = j;
            } else {
                ++i;
            }
        }
        putVarint(delta.data, literalStart - zeroStart);
        putVarint(delta.data, i - literalStart);
        for (std::size_t k = literalStart; k < i; ++k)
            delta.data.push_back(x(k));
    }
    delta.data.shrink_to_fit();
    return delta;
}

void RewindBuffer::apply(const Delta& delta, std::vector<std::uint8_t>& state)
{
    if (state.size() < delta.size)
        state.resize(delta.size, 0);
    std::size_t pos = 0, at = 0;
    while (pos < delta.data.size()) {
        at += getVarint(delta.data, pos);
        const std::size_t len = getVarint(delta.data, pos);
        for (std::size_t k = 0; k < len; ++k, ++at) {
            const std::uint8_t b = delta.data.at(pos++);
            if (at < state.size())
                state[at] ^= b;
            else if (b != 0)
                throw std::logic_error("rewind: corrupt delta");
        }
    }
    state.resize(delta.size);
}

void RewindBuffer::push(std::span<const std::uint8_t> state)
{
    if (hasCurrent_) {
        Delta d = encode(current_, state);
        deltaBytes_ += d.data.size() + sizeof(Delta);
        deltas_.push_back(std::move(d));
    }
    current_.assign(state.begin(), state.end());
    hasCurrent_ = true;
    trim();
}

bool RewindBuffer::pop(std::vector<std::uint8_t>& out)
{
    if (!hasCurrent_)
        return false;
    out = current_;
    if (deltas_.empty()) {
        current_.clear();
        hasCurrent_ = false;
    } else {
        apply(deltas_.back(), current_);
        deltaBytes_ -= deltas_.back().data.size() + sizeof(Delta);
        deltas_.pop_back();
    }
    return true;
}

void RewindBuffer::clear()
{
    current_.clear();
    hasCurrent_ = false;
    deltas_.clear();
    deltaBytes_ = 0;
}

void RewindBuffer::setCapacity(std::size_t bytes)
{
    capacity_ = bytes;
    trim();
}

void RewindBuffer::trim()
{
    while (!deltas_.empty() && memoryUsed() > capacity_) {
        deltaBytes_ -= deltas_.front().data.size() + sizeof(Delta);
        deltas_.pop_front();
    }
}

} // namespace emu
