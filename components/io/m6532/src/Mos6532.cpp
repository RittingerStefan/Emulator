#include "emu/io/Mos6532.h"

namespace emu::io {

void Mos6532::reset()
{
    portA_ = ddrA_ = portB_ = ddrB_ = 0;
    flags_ = 0;
    wrappedThisCycle_ = false;
    timerIrqEnabled_ = edgeIrqEnabled_ = positiveEdge_ = false;
    // The timer runs from power-on; real chips start from an unknown value.
    timer_ = 0xFF;
    interval_ = 1024;
    subTimer_ = 0;
}

void Mos6532::setPortAInput(std::uint8_t levels)
{
    const std::uint8_t before = portAPins();
    portAIn_ = levels;
    checkEdge(before);
}

void Mos6532::checkEdge(std::uint8_t before)
{
    const bool was = before & 0x80;
    const bool now = portAPins() & 0x80;
    if (was != now && now == positiveEdge_)
        flags_ |= kEdgeFlag;
}

std::uint8_t Mos6532::peek(std::uint16_t address) const
{
    if (!(address & 0x0200))
        return ram_[address & 0x7F];
    if (!(address & 0x04)) {
        switch (address & 0x03) {
        case 0: return portAPins();
        case 1: return ddrA_;
        case 2: return static_cast<std::uint8_t>((portB_ & ddrB_) | (portBIn_ & ~ddrB_));
        default: return ddrB_;
        }
    }
    if (address & 0x01)
        return flags_;
    return timer_;
}

std::uint8_t Mos6532::read(std::uint16_t address)
{
    const std::uint8_t value = peek(address);
    if ((address & 0x0204) == 0x0204) {
        if (address & 0x01) {
            flags_ &= static_cast<std::uint8_t>(~kEdgeFlag); // reading the flags clears the PA7 flag
        } else {
            timerIrqEnabled_ = address & 0x08;
            if (!wrappedThisCycle_)
                flags_ &= static_cast<std::uint8_t>(~kTimerFlag);
        }
    }
    return value;
}

void Mos6532::write(std::uint16_t address, std::uint8_t value)
{
    if (!(address & 0x0200)) {
        ram_[address & 0x7F] = value;
        return;
    }
    if (!(address & 0x04)) {
        const std::uint8_t before = portAPins();
        switch (address & 0x03) {
        case 0: portA_ = value; break;
        case 1: ddrA_ = value; break;
        case 2: portB_ = value; break;
        default: ddrB_ = value; break;
        }
        checkEdge(before); // an output bit 7 can trigger the edge detector too
        return;
    }
    if (address & 0x10) {
        static constexpr std::uint16_t kIntervals[4] = {1, 8, 64, 1024};
        timer_ = value;
        interval_ = kIntervals[address & 0x03];
        subTimer_ = static_cast<std::uint16_t>(interval_ - 1); // the first decrement comes on the next cycle
        timerIrqEnabled_ = address & 0x08;
        if (!wrappedThisCycle_)
            flags_ &= static_cast<std::uint8_t>(~kTimerFlag);
    } else {
        positiveEdge_ = address & 0x01;
        edgeIrqEnabled_ = address & 0x02;
    }
}

} // namespace emu::io
