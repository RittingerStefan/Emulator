#pragma once

// 2A03 audio processing unit (NTSC): two pulse channels, triangle, noise, delta modulation
// channel (DMC) and the frame counter, clocked once per CPU cycle.
//
// Reference: NESdev Wiki "APU" and its sub-pages.

#include <array>
#include <cstdint>

namespace emu::systems::nes {

class Apu {
public:
    void reset(bool hard);

    // One CPU cycle.
    void tick();

    std::uint8_t readStatus(std::uint8_t openBus); // $4015
    void writeRegister(std::uint16_t address, std::uint8_t value);

    bool irq() const { return frameIrq_ || dmc_.irq; }

    // The DMC fetches its samples from CPU memory by DMA. The bus checks dmcRequest() before
    // each CPU read, performs the fetch (stalling the CPU) and hands the byte over.
    bool dmcRequest() const { return dmc_.bufferEmpty && dmc_.bytesRemaining > 0; }
    std::uint16_t dmcAddress() const { return dmc_.address; }
    void dmcFill(std::uint8_t value);

    // Current mixer output, 0.0 .. ~1.0.
    float output() const;

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("nes.apu");
        for (auto* p : {&self.pulse_[0], &self.pulse_[1]}) {
            ar.io(p->enabled);
            ar.io(p->duty);
            ar.io(p->step);
            ar.io(p->period);
            ar.io(p->timer);
            ar.io(p->length);
            ar.io(p->lengthHalt);
            serializeEnvelope(p->envelope, ar);
            ar.io(p->sweepEnabled);
            ar.io(p->sweepPeriod);
            ar.io(p->sweepNegate);
            ar.io(p->sweepShift);
            ar.io(p->sweepReload);
            ar.io(p->sweepDivider);
        }
        auto& t = self.triangle_;
        ar.io(t.enabled);
        ar.io(t.period);
        ar.io(t.timer);
        ar.io(t.step);
        ar.io(t.length);
        ar.io(t.control);
        ar.io(t.linearReload);
        ar.io(t.linearCounter);
        ar.io(t.linearReloadFlag);
        auto& n = self.noise_;
        ar.io(n.enabled);
        ar.io(n.mode);
        ar.io(n.period);
        ar.io(n.timer);
        ar.io(n.shift);
        ar.io(n.length);
        ar.io(n.lengthHalt);
        serializeEnvelope(n.envelope, ar);
        auto& d = self.dmc_;
        ar.io(d.irqEnabled);
        ar.io(d.loop);
        ar.io(d.rate);
        ar.io(d.timer);
        ar.io(d.level);
        ar.io(d.sampleAddress);
        ar.io(d.sampleLength);
        ar.io(d.address);
        ar.io(d.bytesRemaining);
        ar.io(d.buffer);
        ar.io(d.bufferEmpty);
        ar.io(d.shift);
        ar.io(d.bitsRemaining);
        ar.io(d.silence);
        ar.io(d.irq);
        ar.io(self.frameMode5_);
        ar.io(self.frameIrqInhibit_);
        ar.io(self.frameIrq_);
        ar.io(self.frameCycle_);
        ar.io(self.frameResetDelay_);
        ar.io(self.pendingFrameValue_);
        ar.io(self.oddCycle_);
    }

private:
    struct Envelope {
        bool start = false;
        bool loop = false;
        bool constant = false;
        std::uint8_t volume = 0; // constant volume, or the divider period
        std::uint8_t divider = 0;
        std::uint8_t decay = 0;

        void clock();
        std::uint8_t output() const { return constant ? volume : decay; }
    };

    template <class Archive, class E>
    static void serializeEnvelope(E& e, Archive& ar)
    {
        ar.io(e.start);
        ar.io(e.loop);
        ar.io(e.constant);
        ar.io(e.volume);
        ar.io(e.divider);
        ar.io(e.decay);
    }

    struct Pulse {
        bool enabled = false;
        std::uint8_t duty = 0;
        std::uint8_t step = 0;
        std::uint16_t period = 0;
        std::uint16_t timer = 0;
        std::uint8_t length = 0;
        bool lengthHalt = false;
        Envelope envelope;
        bool sweepEnabled = false;
        std::uint8_t sweepPeriod = 0;
        bool sweepNegate = false;
        std::uint8_t sweepShift = 0;
        bool sweepReload = false;
        std::uint8_t sweepDivider = 0;

        int sweepTarget(bool onesComplement) const;
        bool muted(bool onesComplement) const;
    };

    struct Triangle {
        bool enabled = false;
        std::uint16_t period = 0;
        std::uint16_t timer = 0;
        std::uint8_t step = 0;
        std::uint8_t length = 0;
        bool control = false; // also halts the length counter
        std::uint8_t linearReload = 0;
        std::uint8_t linearCounter = 0;
        bool linearReloadFlag = false;
    };

    struct Noise {
        bool enabled = false;
        bool mode = false;
        std::uint16_t period = 4;
        std::uint16_t timer = 0;
        std::uint16_t shift = 1;
        std::uint8_t length = 0;
        bool lengthHalt = false;
        Envelope envelope;
    };

    struct Dmc {
        bool irqEnabled = false;
        bool loop = false;
        std::uint16_t rate = 428;
        std::uint16_t timer = 428;
        std::uint8_t level = 0;
        std::uint16_t sampleAddress = 0xC000;
        std::uint16_t sampleLength = 1;
        std::uint16_t address = 0xC000;
        std::uint16_t bytesRemaining = 0;
        std::uint8_t buffer = 0;
        bool bufferEmpty = true;
        std::uint8_t shift = 0;
        std::uint8_t bitsRemaining = 8;
        bool silence = true;
        bool irq = false;
    };

    void quarterFrame();
    void halfFrame();
    void clockFrameCounter();
    void clockPulseSweep(Pulse& p, bool onesComplement);
    void startDmcSample();

    std::array<Pulse, 2> pulse_{};
    Triangle triangle_;
    Noise noise_;
    Dmc dmc_;

    bool frameMode5_ = false;
    bool frameIrqInhibit_ = false;
    bool frameIrq_ = false;
    std::uint32_t frameCycle_ = 0;
    std::uint8_t frameResetDelay_ = 0; // $4017 writes take effect after 3-4 cycles
    std::uint8_t pendingFrameValue_ = 0;
    bool oddCycle_ = false;
};

} // namespace emu::systems::nes
