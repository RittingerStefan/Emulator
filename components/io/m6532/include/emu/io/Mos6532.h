#pragma once

// MOS 6532 RIOT ("RAM-I/O-Timer"): 128 bytes of RAM, two 8-bit I/O ports with data direction
// registers, an 8-bit interval timer with a 1 / 8 / 64 / 1024 prescaler, and an edge detector
// on port A bit 7. Used by the Atari 2600 (and the KIM-1, Atari 7800, disk drives, ...).
//
// Addressing (chip-relative, as the 2600 wires it):
//   RS (A9) = 0                 RAM, A6-A0
//   RS = 1, A2 = 0              ports: A1-A0 = port A data, port A DDR, port B data, port B DDR
//   RS = 1, A2 = 1, write       A4 = 1: timer, A1-A0 = prescaler 1/8/64/1024, A3 = enable IRQ
//                               A4 = 0: edge detect control, A0 = positive edge, A1 = enable IRQ
//   RS = 1, A2 = 1, read        A0 = 0: timer (A3 = enable IRQ), A0 = 1: interrupt flags
//
// Timer (per the MOS datasheet; edge cases as in Stella's M6532): writing loads the counter,
// selects the prescaler and clears the timer flag. The counter decrements on the next cycle and
// then once per prescaler period (the prescaler runs freely). When it passes zero it wraps to
// $FF, sets the timer flag, and decrements every cycle while the flag stays set: the value read
// is then minus the cycles since the interrupt. Reading or writing the timer clears the flag,
// except in the very cycle it was set; counting then continues at the prescaler rate.
//
// Port A pins read as (output latch | ~DDR) & external levels: a pin driven high by the chip can
// still be pulled low from outside. Port B output bits read back the latch.
//
// The interrupt output (/IRQ) is not connected on the 2600; irq() reports it for other users.

#include <array>
#include <cstdint>

namespace emu::io {

class Mos6532 {
public:
    static constexpr std::uint8_t kTimerFlag = 0x80;
    static constexpr std::uint8_t kEdgeFlag = 0x40;

    // Power-on / reset: ports become inputs, interrupts are disabled, and the timer runs from
    // $FF at 1024T (real chips start from an unknown value). RAM is left alone: systems fill it
    // as they see fit (the real contents at power-on are random).
    void reset();

    std::uint8_t read(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);
    // Reads without side effects (debugger).
    std::uint8_t peek(std::uint16_t address) const;

    // Advances the timer by one clock (one CPU cycle on the 2600).
    void tick()
    {
        wrappedThisCycle_ = false;
        const bool step = subTimer_ == interval_ - 1;
        subTimer_ = static_cast<std::uint16_t>((subTimer_ + 1) & (interval_ - 1));
        if (flags_ & kTimerFlag) {
            // After the interrupt: one per cycle.
            --timer_;
            wrappedThisCycle_ = timer_ == 0xFF;
        } else if (step) {
            if (timer_ == 0) {
                timer_ = 0xFF; // underflow
                flags_ |= kTimerFlag;
                wrappedThisCycle_ = true;
            } else {
                --timer_;
            }
        }
    }
    void tick(std::uint32_t cycles)
    {
        while (cycles--)
            tick();
    }

    // Levels driven onto the port pins from outside (1 = high). Bits configured as outputs
    // read back the output register instead.
    void setPortAInput(std::uint8_t levels);
    void setPortBInput(std::uint8_t levels) { portBIn_ = levels; }
    // What the chip drives on its outputs (input bits read as 1, i.e. pulled up).
    std::uint8_t portAOutput() const { return static_cast<std::uint8_t>((portA_ & ddrA_) | ~ddrA_); }
    std::uint8_t portBOutput() const { return static_cast<std::uint8_t>((portB_ & ddrB_) | ~ddrB_); }

    bool irq() const
    {
        return ((flags_ & kTimerFlag) && timerIrqEnabled_) || ((flags_ & kEdgeFlag) && edgeIrqEnabled_);
    }

    // --- inspection -----------------------------------------------------------------------
    std::array<std::uint8_t, 128>& ram() { return ram_; }
    const std::array<std::uint8_t, 128>& ram() const { return ram_; }
    std::uint8_t timer() const { return timer_; }
    int interval() const { return interval_; }
    int prescaler() const { return subTimer_; } // cycles into the current prescaler period
    std::uint8_t flags() const { return flags_; }
    std::uint8_t ddrA() const { return ddrA_; }
    std::uint8_t ddrB() const { return ddrB_; }
    std::uint8_t portARegister() const { return portA_; }
    std::uint8_t portBRegister() const { return portB_; }

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("m6532");
        ar.io(self.ram_);
        ar.io(self.portA_);
        ar.io(self.ddrA_);
        ar.io(self.portB_);
        ar.io(self.ddrB_);
        ar.io(self.portAIn_);
        ar.io(self.portBIn_);
        ar.io(self.timer_);
        ar.io(self.interval_);
        ar.io(self.subTimer_);
        ar.io(self.flags_);
        ar.io(self.wrappedThisCycle_);
        ar.io(self.timerIrqEnabled_);
        ar.io(self.edgeIrqEnabled_);
        ar.io(self.positiveEdge_);
    }

private:
    std::uint8_t portAPins() const { return static_cast<std::uint8_t>((portA_ | ~ddrA_) & portAIn_); }
    void checkEdge(std::uint8_t before);

    std::array<std::uint8_t, 128> ram_{};
    std::uint8_t portA_ = 0, ddrA_ = 0, portB_ = 0, ddrB_ = 0;
    std::uint8_t portAIn_ = 0xFF, portBIn_ = 0xFF;
    std::uint8_t timer_ = 0;
    std::uint16_t interval_ = 1024;
    std::uint16_t subTimer_ = 0;
    std::uint8_t flags_ = 0;
    bool wrappedThisCycle_ = false;
    bool timerIrqEnabled_ = false;
    bool edgeIrqEnabled_ = false;
    bool positiveEdge_ = false;
};

} // namespace emu::io
