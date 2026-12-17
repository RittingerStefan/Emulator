#pragma once

// Debugger interface. A system that supports debugging returns an IDebugger from
// ISystem::debugger(); the frontend's debugger windows (disassembly, registers, memory,
// breakpoints, viewers) use nothing else, so they work for every such system.
//
// Execution control: the system checks DebugControl before every instruction while running a
// frame. When a breakpoint triggers, runFrame() returns early with the frame unfinished and
// DebugControl::takeBreak() reports why; the next runFrame() continues the same frame.

#include "emu/Video.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace emu {

struct RegisterInfo {
    std::string group;      // e.g. "CPU", "PPU"
    std::string name;       // e.g. "A", "PC"
    int bits = 8;           // display width
    std::uint64_t value = 0;
    std::string flags;      // optional: one letter per bit, most significant first, '-' = unused
    bool editable = false;  // can be changed with IDebugger::setRegister()
    bool hex = true;        // false: shown in decimal (counters)
};

struct MemoryRegion {
    std::string name;
    std::uint32_t size = 0;
    bool writable = false;
};

struct Instruction {
    std::string text;    // e.g. "LDA $0300,X"
    int length = 1;      // bytes
    bool isCall = false; // subroutine call: "step over" runs until the next instruction
};

// A view rendered by the system for inspection: tiles, tile maps, sprites, palettes, ...
struct DebugView {
    struct Setting {
        std::string name;
        std::vector<std::string> choices;
        int defaultChoice = 0;
    };
    std::string name;
    int width = 0;
    int height = 0;
    std::vector<Setting> settings;
};

enum BreakKind : std::uint8_t {
    BreakExecute = 1, // reaching an instruction in the range
    BreakRead = 2,    // any CPU bus read in the range (dummy reads included)
    BreakWrite = 4,   // any CPU bus write in the range
};

// Addresses are in the CPU's address space (memory region 0).
struct Breakpoint {
    std::uint32_t start = 0;
    std::uint32_t end = 0; // inclusive
    std::uint8_t kinds = BreakExecute;
    bool enabled = true;

    bool contains(std::uint32_t address) const { return address >= start && address <= end; }
};

struct BreakEvent {
    enum class Reason { Breakpoint, Watchpoint, RunTo };
    Reason reason = Reason::Breakpoint;
    std::uint32_t pc = 0;            // next instruction to execute
    std::uint32_t instructionPc = 0; // watchpoints: the instruction that made the access
    std::uint32_t address = 0;       // watchpoints: the address accessed
    bool write = false;
};

// Breakpoint bookkeeping shared by all systems. The frontend configures it; the system calls
// shouldStop() before each instruction (only while active()) and memoryAccess() for each bus
// access (only while watchingMemory()), so it costs nothing when no breakpoints are set.
class DebugControl {
public:
    // --- frontend side ------------------------------------------------------------------
    void setBreakpoints(std::vector<Breakpoint> breakpoints);
    const std::vector<Breakpoint>& breakpoints() const { return breakpoints_; }

    void runTo(std::uint32_t address); // one-shot breakpoint ("step over", "run to cursor")
    void cancelRunTo();

    // Why the last runFrame() stopped early, if it did. Clears the event.
    std::optional<BreakEvent> takeBreak();

    // While suspended (e.g. replaying frames for rewind) nothing triggers.
    void setSuspended(bool suspended);

    // Forget the instruction being resumed from and any pending watchpoint hit. Call after
    // loading a state, resetting or editing the program counter.
    void resetExecution();

    // --- system side ----------------------------------------------------------------------
    bool active() const { return active_; }
    bool watchingMemory() const { return watching_; }

    // Called before executing the instruction at `pc`; true = stop without executing it.
    bool shouldStop(std::uint32_t pc);

    void memoryAccess(std::uint32_t address, bool write);

    // Called by IDebugger::stepInstruction() implementations after the step: the next run
    // starts with the instruction at `pc` without stopping on it.
    void stepped(std::uint32_t pc);

private:
    bool stop(std::uint32_t pc, BreakEvent event);
    void update();

    std::vector<Breakpoint> breakpoints_;
    std::optional<std::uint32_t> runTo_;
    std::optional<BreakEvent> event_;
    bool suspended_ = false;
    bool active_ = false;
    bool watching_ = false;
    bool hasExecute_ = false;

    // Resuming from a stop must execute the instruction it stopped at.
    bool skipArmed_ = false;
    std::uint32_t skipPc_ = 0;

    std::uint32_t lastPc_ = 0; // instruction being executed (for watchpoint reports)
    bool pendingWatch_ = false;
    std::uint32_t watchAddress_ = 0;
    bool watchWrite_ = false;
};

class IDebugger {
public:
    virtual ~IDebugger() = default;

    // --- CPU ----------------------------------------------------------------------------
    virtual std::vector<RegisterInfo> registers() = 0;
    // `index` into registers(); ignored for registers that are not editable.
    virtual void setRegister(std::size_t /*index*/, std::uint64_t /*value*/) {}
    virtual std::uint32_t programCounter() = 0;

    // --- memory -------------------------------------------------------------------------
    // Region 0 is the CPU's address space: disassembly and breakpoints refer to it.
    virtual const std::vector<MemoryRegion>& memoryRegions() = 0;
    // Reads without side effects (no register reads, no time passing).
    virtual std::uint8_t peek(int region, std::uint32_t address) = 0;
    // Writes directly to memory; ignored where that is not possible (e.g. I/O registers).
    virtual void poke(int /*region*/, std::uint32_t /*address*/, std::uint8_t /*value*/) {}

    // --- code ---------------------------------------------------------------------------
    virtual Instruction disassemble(std::uint32_t address) = 0;

    // --- execution ----------------------------------------------------------------------
    // Executes one instruction (or one interrupt entry). frame() then shows the partly
    // drawn picture where the system can.
    virtual void stepInstruction() = 0;
    virtual DebugControl& control() = 0;

    // --- viewers ------------------------------------------------------------------------
    virtual const std::vector<DebugView>& views()
    {
        static const std::vector<DebugView> none;
        return none;
    }
    // `settings` holds one choice index per DebugView::settings entry.
    virtual void renderView(int /*view*/, std::span<const int> /*settings*/, FrameBuffer& /*out*/) {}
    // Tooltip text for a pixel of a view (e.g. the tile under the mouse); empty for none.
    virtual std::string describeView(int /*view*/, std::span<const int> /*settings*/, int /*x*/, int /*y*/)
    {
        return {};
    }
};

} // namespace emu
