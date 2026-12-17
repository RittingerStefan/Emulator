#pragma once

// History of save states for rewinding, kept within a memory budget.
//
// Consecutive states of an emulated machine differ in few bytes, so only the newest state is
// stored whole. Every older state is stored as the difference to the state after it (XOR,
// with runs of zero bytes compressed away). Stepping back applies the newest difference to
// the newest state; dropping the oldest state just drops the oldest difference. A typical
// NES state (~15 KiB) costs a few hundred bytes per frame this way.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace emu {

class RewindBuffer {
public:
    explicit RewindBuffer(std::size_t capacityBytes = 32u << 20) : capacity_(capacityBytes) {}

    // Adds the newest state. Drops the oldest states once the budget is exceeded (the newest
    // state is always kept).
    void push(std::span<const std::uint8_t> state);

    // Removes the newest state and returns it in `out`. Returns false if the buffer is empty.
    bool pop(std::vector<std::uint8_t>& out);

    void clear();

    std::size_t size() const { return hasCurrent_ ? deltas_.size() + 1 : 0; }
    bool empty() const { return !hasCurrent_; }
    std::size_t memoryUsed() const { return current_.size() + deltaBytes_; }

    std::size_t capacity() const { return capacity_; }
    void setCapacity(std::size_t bytes);

private:
    struct Delta {
        std::uint32_t size = 0;         // size of the older state
        std::vector<std::uint8_t> data; // encoded XOR difference
    };

    static Delta encode(std::span<const std::uint8_t> older, std::span<const std::uint8_t> newer);
    static void apply(const Delta& delta, std::vector<std::uint8_t>& state); // newer -> older
    void trim();

    std::size_t capacity_;
    std::vector<std::uint8_t> current_;
    bool hasCurrent_ = false;
    std::deque<Delta> deltas_; // oldest first
    std::size_t deltaBytes_ = 0;
};

} // namespace emu
