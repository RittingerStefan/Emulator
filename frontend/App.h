#pragma once

#include "AudioOutput.h"
#include "DebuggerUi.h"
#include "Hotkeys.h"
#include "InputMapper.h"
#include "RomLibrary.h"
#include "Settings.h"

#include "emu/Rewind.h"
#include "emu/SystemRegistry.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace frontend {

struct LaunchOptions {
    std::string romPath;  // optional ROM to open at start-up (UTF-8)
    std::string systemId; // optional forced system
};

// The desktop application: owns the window, drives the running ISystem and draws the UI.
// It only ever talks to systems through emu::ISystem / emu::SystemRegistry.
class App {
public:
    App(SDL_Window* window, SDL_Renderer* renderer);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int run(const LaunchOptions& options);

private:
    // --- system lifecycle ------------------------------------------------------------
    bool openRom(const std::filesystem::path& path, const std::string& forcedSystem = {});
    bool startSystem(const emu::SystemDescriptor& descriptor, std::vector<std::uint8_t> rom,
                     const std::filesystem::path& romPath);
    void closeSystem();
    void reset(bool hard);
    void setPaused(bool paused);

    // --- persistence -----------------------------------------------------------------
    std::filesystem::path userFile(const char* folder, const std::string& extension) const;
    void loadBattery();
    void saveBattery();
    void saveStateSlot();
    void loadStateSlot();
    void loadSettings();
    void saveSettings();
    void addRecent(const std::filesystem::path& path);
    void takeScreenshot();

    // --- main loop -------------------------------------------------------------------
    void handleEvent(const SDL_Event& event);
    void handleHotkey(Action action);
    bool hotkeysEnabled() const;
    void stepEmulation(double seconds);
    void runOneFrame();
    bool rewindStep();
    void drainAudio(bool play);
    bool checkBreak();
    void runDebuggerCommands();
    void updateVsyncLock();

    // --- drawing ---------------------------------------------------------------------
    void drawGame(float topInset);
    float drawMenuBar();
    void drawOptionsMenu();
    void drawWindows();
    void drawControlsWindow();
    void drawLibraryWindow();
    void drawNotifications();
    void notify(std::string message);
    void updateTitle();
    std::string shortcut(Action action) const;

    // --- file dialogs (callbacks may arrive on another thread) -------------------------
    enum class DialogKind { OpenRom, LibraryFolder };
    void showOpenDialog();
    void showFolderDialog();
    static void SDLCALL onOpenDialogResult(void* userdata, const char* const* files, int filter);
    static void SDLCALL onFolderDialogResult(void* userdata, const char* const* files, int filter);

    SDL_Window* window_;
    SDL_Renderer* renderer_;
    SDL_Texture* texture_ = nullptr;
    int textureW_ = 0, textureH_ = 0;

    emu::SystemRegistry registry_;
    const emu::SystemDescriptor* descriptor_ = nullptr;
    std::unique_ptr<emu::ISystem> system_;
    std::filesystem::path romPath_; // empty when started without a ROM

    Settings settings_;
    Hotkeys hotkeys_;
    std::optional<Action> hotkeyCapture_; // waiting for a new shortcut
    InputMapper input_;
    AudioOutput audio_;
    std::vector<std::int16_t> audioScratch_;
    RomLibrary library_{registry_};
    std::vector<std::string> recent_; // UTF-8 paths, most recent first
    DebuggerUi debugger_;
    std::vector<DebuggerUi::Command> debuggerCommands_;

    std::filesystem::path userDir_;
    std::string imguiIniPath_;

    bool running_ = true;
    bool paused_ = false;
    int stateSlot_ = 1;
    std::uint64_t tick_ = 0; // changes whenever the emulated machine changed

    // rewind
    emu::RewindBuffer rewind_;
    bool rewindEnabled_ = true;
    int rewindMegabytes_ = 64;
    bool rewinding_ = false;
    bool rewindPrimed_ = false; // the newest buffered state is the one before the shown frame
    std::vector<std::uint8_t> rewindScratch_;

    // fast-forward
    bool fastForwardToggled_ = false;
    bool fastForwarding_ = false;
    int fastForwardSpeed_ = 2; // index into kFastForwardSpeeds

    // frame pacing
    bool vsync_ = false;
    bool vsyncLocked_ = false; // monitor refresh ~= system fps: run exactly one frame per refresh
    double accumulator_ = 0.0;

    // stats
    double statsTimer_ = 0.0;
    int statsFrames_ = 0;
    double emulatedFps_ = 0.0;

    // view options
    bool integerScale_ = false;
    bool keepAspect_ = true;
    bool showStats_ = false;
    bool showControls_ = false;
    bool showLibrary_ = false;
    bool showAbout_ = false;
    bool showImGuiDemo_ = false;

    // library window
    char libraryFilter_[128] = {};

    struct Notification {
        std::string text;
        std::uint64_t expiresNs;
    };
    std::deque<Notification> notifications_;

    std::vector<std::string> dialogFilterStorage_;
    std::vector<SDL_DialogFileFilter> dialogFilters_;
    std::mutex dialogMutex_;
    std::vector<std::pair<DialogKind, std::string>> dialogResults_;
};

} // namespace frontend
