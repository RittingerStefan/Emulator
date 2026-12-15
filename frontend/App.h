#pragma once

#include "AudioOutput.h"
#include "InputMapper.h"

#include "emu/SystemRegistry.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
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

    // --- main loop -------------------------------------------------------------------
    void handleEvent(const SDL_Event& event);
    void handleHotkey(const SDL_KeyboardEvent& key);
    void stepEmulation(double seconds);
    void runOneFrame();
    void updateVsyncLock();

    // --- drawing ---------------------------------------------------------------------
    void drawGame(float topInset);
    float drawMenuBar();
    void drawOptionsMenu();
    void drawWindows();
    void drawNotifications();
    void notify(std::string message);
    void updateTitle();

    // --- file dialog (callback may arrive on another thread) -------------------------
    void showOpenDialog();
    static void SDLCALL onDialogResult(void* userdata, const char* const* files, int filter);

    SDL_Window* window_;
    SDL_Renderer* renderer_;
    SDL_Texture* texture_ = nullptr;
    int textureW_ = 0, textureH_ = 0;

    emu::SystemRegistry registry_;
    const emu::SystemDescriptor* descriptor_ = nullptr;
    std::unique_ptr<emu::ISystem> system_;
    std::filesystem::path romPath_; // empty when started without a ROM

    InputMapper input_;
    AudioOutput audio_;
    std::vector<std::int16_t> audioScratch_;

    std::filesystem::path userDir_;
    std::string imguiIniPath_;

    // System options picked in the UI, per system id (kept for the session).
    std::map<std::string, std::map<std::string, int>> optionChoices_;

    bool running_ = true;
    bool paused_ = false;
    int stateSlot_ = 1;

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
    bool showAbout_ = false;
    bool showImGuiDemo_ = false;

    struct Notification {
        std::string text;
        std::uint64_t expiresNs;
    };
    std::deque<Notification> notifications_;

    std::vector<std::string> dialogFilterStorage_;
    std::vector<SDL_DialogFileFilter> dialogFilters_;
    std::mutex dialogMutex_;
    std::optional<std::string> dialogResult_;
};

} // namespace frontend
