#include "emu/Debug.h"

#include <algorithm>

namespace emu {

void DebugControl::setBreakpoints(std::vector<Breakpoint> breakpoints)
{
    breakpoints_ = std::move(breakpoints);
    update();
}

void DebugControl::runTo(std::uint32_t address)
{
    runTo_ = address;
    update();
}

void DebugControl::cancelRunTo()
{
    runTo_.reset();
    update();
}

std::optional<BreakEvent> DebugControl::takeBreak()
{
    auto event = event_;
    event_.reset();
    return event;
}

void DebugControl::setSuspended(bool suspended)
{
    suspended_ = suspended;
    update();
}

void DebugControl::resetExecution()
{
    skipArmed_ = false;
    pendingWatch_ = false;
    event_.reset();
    update();
}

void DebugControl::update()
{
    hasExecute_ = std::any_of(breakpoints_.begin(), breakpoints_.end(),
                              [](const Breakpoint& b) { return b.enabled && (b.kinds & BreakExecute); });
    const bool hasWatch = std::any_of(breakpoints_.begin(), breakpoints_.end(), [](const Breakpoint& b) {
        return b.enabled && (b.kinds & (BreakRead | BreakWrite));
    });
    watching_ = !suspended_ && hasWatch;
    // Watchpoints need shouldStop() too: it tracks the current instruction and reports hits.
    active_ = !suspended_ && (hasExecute_ || hasWatch || runTo_ || pendingWatch_ || skipArmed_);
}

bool DebugControl::stop(std::uint32_t pc, BreakEvent event)
{
    event.pc = pc;
    event_ = event;
    skipArmed_ = true;
    skipPc_ = pc;
    runTo_.reset();
    update();
    return true;
}

bool DebugControl::shouldStop(std::uint32_t pc)
{
    if (pendingWatch_) {
        pendingWatch_ = false;
        BreakEvent e;
        e.reason = BreakEvent::Reason::Watchpoint;
        e.instructionPc = lastPc_;
        e.address = watchAddress_;
        e.write = watchWrite_;
        return stop(pc, e);
    }
    lastPc_ = pc;
    if (skipArmed_) {
        skipArmed_ = false;
        update();
        if (pc == skipPc_)
            return false;
    }
    if (runTo_ && *runTo_ == pc) {
        BreakEvent e;
        e.reason = BreakEvent::Reason::RunTo;
        return stop(pc, e);
    }
    if (hasExecute_) {
        for (const auto& b : breakpoints_) {
            if (b.enabled && (b.kinds & BreakExecute) && b.contains(pc)) {
                BreakEvent e;
                e.reason = BreakEvent::Reason::Breakpoint;
                return stop(pc, e);
            }
        }
    }
    return false;
}

void DebugControl::memoryAccess(std::uint32_t address, bool write)
{
    if (pendingWatch_)
        return; // report the first access only
    const std::uint8_t kind = write ? BreakWrite : BreakRead;
    for (const auto& b : breakpoints_) {
        if (b.enabled && (b.kinds & kind) && b.contains(address)) {
            pendingWatch_ = true;
            watchAddress_ = address;
            watchWrite_ = write;
            update();
            return;
        }
    }
}

void DebugControl::stepped(std::uint32_t pc)
{
    pendingWatch_ = false;
    skipArmed_ = true;
    skipPc_ = pc;
    update();
}

} // namespace emu
