#pragma once

#include "emu/Debug.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace frontend {

// The debugger windows: disassembly with breakpoints and execution control, registers,
// memory viewer/editor and the system's viewers (tiles, maps, sprites, palettes). Works with
// any system through emu::IDebugger; execution requests go back to the App as commands.
class DebuggerUi {
public:
    enum class CommandType { Continue, Pause, StepInto, StepOver, RunFrame, RunTo };
    struct Command {
        CommandType type;
        std::uint32_t address = 0; // RunTo
    };

    explicit DebuggerUi(SDL_Renderer* renderer) : renderer_(renderer) {}
    ~DebuggerUi();

    DebuggerUi(const DebuggerUi&) = delete;
    DebuggerUi& operator=(const DebuggerUi&) = delete;

    bool showDebugger = false;
    bool showMemory = false;
    bool showViewers = false;

    // A different system (or none) is running: forget its addresses, textures and settings.
    void systemChanged();
    // Execution stopped (breakpoint, step): show the current instruction.
    void onStopped(const std::string& status);

    // `tick` changes whenever emulation advanced, so viewers know when to redraw.
    void draw(emu::IDebugger* debugger, bool paused, std::uint64_t tick, std::vector<Command>& commands);

    // Shortcuts that work while a debugger window has keyboard focus.
    void handleShortcuts(emu::IDebugger& debugger, bool paused, std::vector<Command>& commands);

private:
    struct MemoryTrack {
        std::vector<std::uint8_t> last;
        std::vector<float> changedAt;
    };
    struct ViewState {
        std::vector<int> settings;
        emu::FrameBuffer image;
        SDL_Texture* texture = nullptr;
        std::uint64_t tick = ~0ull;
        double renderedAt = -1.0;
        int zoom = 2;
        bool dirty = true;
    };

    void drawDebuggerWindow(emu::IDebugger& dbg, bool paused, std::vector<Command>& commands);
    void drawDisassembly(emu::IDebugger& dbg, bool paused, std::vector<Command>& commands);
    void drawRegisters(emu::IDebugger& dbg, bool paused);
    void drawBreakpoints(emu::IDebugger& dbg);
    void drawMemoryWindow(emu::IDebugger& dbg);
    void drawViewersWindow(emu::IDebugger& dbg, std::uint64_t tick);

    std::uint32_t wrap(emu::IDebugger& dbg, std::int64_t address) const;
    std::uint32_t previousInstruction(emu::IDebugger& dbg, std::uint32_t address);
    bool hasExecuteBreakpoint(emu::IDebugger& dbg, std::uint32_t address) const;
    void toggleBreakpoint(emu::IDebugger& dbg, std::uint32_t address);
    void releaseTextures();

    SDL_Renderer* renderer_;
    std::string status_;

    // disassembly
    std::uint32_t viewAddress_ = 0;
    bool followPc_ = true;
    bool centreOnPc_ = true;
    std::optional<std::uint32_t> selected_;
    char gotoText_[16] = {};

    // breakpoint form
    char breakText_[32] = {};
    bool breakExec_ = true;
    bool breakRead_ = false;
    bool breakWrite_ = false;
    std::string breakError_;

    // memory
    int memRegion_ = 0;
    std::optional<std::uint32_t> memSelected_;
    bool memSecondNibble_ = false;
    std::optional<std::uint32_t> memScrollTo_;
    char memGoto_[16] = {};
    std::vector<MemoryTrack> tracks_;

    // viewers
    std::vector<ViewState> views_;
};

} // namespace frontend
