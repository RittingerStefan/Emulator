#include "App.h"

#include "emu/StateFile.h"
#include "emu/Util.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <random>

namespace frontend {

namespace fs = std::filesystem;

namespace {

constexpr const char* kAppName = "Emulator";
constexpr std::uint64_t kNotificationNs = 2'500'000'000ull;
constexpr int kMaxCatchUpFrames = 4;
constexpr std::size_t kMaxRecent = 10;

// Fast-forward multipliers; 0 = as fast as possible.
constexpr std::array<int, 5> kFastForwardSpeeds = {2, 3, 4, 8, 0};
constexpr std::array<int, 6> kRewindSizes = {16, 32, 64, 128, 256, 512}; // MiB
// Unlimited fast-forward runs frames for this long per UI frame.
constexpr std::uint64_t kUnlimitedBudgetNs = 12'000'000ull;

std::string speedLabel(int speed) { return speed == 0 ? std::string("Unlimited") : std::to_string(speed) + "x"; }

bool isModifierKey(SDL_Scancode key)
{
    return key == SDL_SCANCODE_LCTRL || key == SDL_SCANCODE_RCTRL || key == SDL_SCANCODE_LSHIFT ||
           key == SDL_SCANCODE_RSHIFT || key == SDL_SCANCODE_LALT || key == SDL_SCANCODE_RALT ||
           key == SDL_SCANCODE_LGUI || key == SDL_SCANCODE_RGUI;
}

std::string formatAddress(emu::IDebugger& dbg, std::uint32_t address)
{
    const auto& regions = dbg.memoryRegions();
    const int digits = !regions.empty() && regions[0].size > 0x10000 ? 6 : 4;
    char text[16];
    std::snprintf(text, sizeof text, "$%0*X", digits, address);
    return text;
}

} // namespace

// =====================================================================================
// Construction
// =====================================================================================

App::App(SDL_Window* window, SDL_Renderer* renderer) : window_(window), renderer_(renderer), debugger_(renderer)
{
    emu::registerAllSystems(registry_);

    if (char* pref = SDL_GetPrefPath("Licenta", kAppName)) {
        userDir_ = emu::pathFromUtf8(pref);
        SDL_free(pref);
    }
    loadSettings();

    vsync_ = SDL_SetRenderVSync(renderer_, 1);

    // Dear ImGui, scaled for the monitor's DPI.
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    imguiIniPath_ = emu::pathToUtf8(userDir_ / "imgui.ini");
    io.IniFilename = userDir_.empty() ? nullptr : imguiIniPath_.c_str();

    ImGui::StyleColorsDark();
    const float scale = SDL_GetWindowDisplayScale(window_);
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;

    ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer3_Init(renderer_);

    // File dialog filters: one entry with every supported extension, one per system, "all".
    std::string all;
    std::vector<std::pair<std::string, std::string>> filters;
    for (const auto& d : registry_.all()) {
        std::string patterns;
        for (const auto& ext : d.extensions) {
            const std::string bare = ext.starts_with('.') ? ext.substr(1) : ext;
            patterns += (patterns.empty() ? "" : ";") + bare;
            all += (all.empty() ? "" : ";") + bare;
        }
        if (!patterns.empty())
            filters.emplace_back(d.name, patterns);
    }
    filters.insert(filters.begin(), {"All supported ROMs", all});
    filters.emplace_back("All files", "*");
    for (const auto& [name, pattern] : filters) {
        dialogFilterStorage_.push_back(name);
        dialogFilterStorage_.push_back(pattern);
    }
    // Pointers are taken only after the storage vector stops growing.
    for (std::size_t i = 0; i < dialogFilterStorage_.size(); i += 2)
        dialogFilters_.push_back({dialogFilterStorage_[i].c_str(), dialogFilterStorage_[i + 1].c_str()});

    if (!library_.folders().empty())
        library_.rescan();
}

App::~App()
{
    closeSystem();
    saveSettings();
    if (texture_)
        SDL_DestroyTexture(texture_);
    debugger_.systemChanged(); // releases its textures while the renderer still exists
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

// =====================================================================================
// System lifecycle
// =====================================================================================

bool App::openRom(const fs::path& path, const std::string& forcedSystem)
{
    auto rom = emu::readFile(path);
    if (!rom) {
        notify("Cannot read " + emu::pathToUtf8(path.filename()));
        return false;
    }

    const emu::SystemDescriptor* descriptor =
        forcedSystem.empty() ? registry_.detect(*rom, emu::lowerExtension(path)) : registry_.find(forcedSystem);
    if (!descriptor) {
        notify(forcedSystem.empty() ? "No system recognises " + emu::pathToUtf8(path.filename())
                                    : "Unknown system '" + forcedSystem + "'");
        return false;
    }
    if (!startSystem(*descriptor, std::move(*rom), path))
        return false;
    addRecent(path);
    return true;
}

bool App::startSystem(const emu::SystemDescriptor& descriptor, std::vector<std::uint8_t> rom, const fs::path& romPath)
{
    if (rom.empty() && !descriptor.romOptional) {
        notify(descriptor.name + " needs a ROM");
        return false;
    }

    auto system = descriptor.create();

    // Options chosen earlier for this system (set before loading so they apply at power-on).
    for (const auto& option : system->info().options) {
        const int choice = settings_.getInt("option." + descriptor.id + "." + option.id, -1);
        if (choice >= 0)
            system->setOption(option.id, choice);
    }

    emu::LoadOptions options;
    options.romName = emu::pathToUtf8(romPath.filename());
    options.entropySeed = (std::uint64_t{std::random_device{}()} << 32) ^ std::random_device{}();
    options.loadAuxFile = [this, romDir = romPath.parent_path()](std::string_view name)
        -> std::optional<std::vector<std::uint8_t>> {
        // BIOS / boot ROMs: next to the ROM first, then in the user's bios folder.
        const fs::path file = emu::pathFromUtf8(name);
        if (!romDir.empty())
            if (auto data = emu::readFile(romDir / file))
                return data;
        return emu::readFile(userDir_ / "bios" / file);
    };

    if (auto result = system->loadRom(rom, options); !result) {
        notify("Failed to load: " + result.error); // the current game keeps running
        return false;
    }

    closeSystem();
    system_ = std::move(system);
    descriptor_ = &descriptor;
    romPath_ = romPath;
    paused_ = false;
    accumulator_ = 0.0;
    rewind_.clear();
    rewindPrimed_ = false;
    debugger_.systemChanged();
    ++tick_;

    const emu::SystemInfo& info = system_->info();
    input_.setLayout(info.input);
    input_.load(settings_, descriptor.id);
    audio_.open(info.audio);
    audioScratch_.resize(static_cast<std::size_t>(info.audio.sampleRate * info.audio.channels));
    loadBattery();
    updateVsyncLock();
    updateTitle();
    notify("Started " + descriptor.name);
    return true;
}

void App::closeSystem()
{
    if (!system_)
        return;
    saveBattery();
    audio_.close();
    system_.reset();
    descriptor_ = nullptr;
    romPath_.clear();
    rewind_.clear();
    input_.cancelCapture();
    debugger_.systemChanged();
    ++tick_;
    updateTitle();
}

void App::reset(bool hard)
{
    if (!system_)
        return;
    system_->reset(hard);
    audio_.clear();
    ++tick_;
    notify(hard ? "Power cycled" : "Reset");
}

void App::setPaused(bool paused)
{
    paused_ = paused;
    audio_.setPaused(paused);
    accumulator_ = 0.0;
}

// =====================================================================================
// Persistence
// =====================================================================================

fs::path App::userFile(const char* folder, const std::string& extension) const
{
    const std::string stem = romPath_.empty() ? "_no_rom" : emu::pathToUtf8(romPath_.stem());
    return userDir_ / folder / descriptor_->id / emu::pathFromUtf8(stem + extension);
}

void App::loadBattery()
{
    auto ram = system_->batteryRam();
    if (ram.empty())
        return;
    if (auto data = emu::readFile(userFile("saves", ".sav"))) {
        if (data->size() == ram.size())
            std::copy(data->begin(), data->end(), ram.begin());
        else
            notify("Ignoring save file with unexpected size");
    }
}

void App::saveBattery()
{
    auto ram = system_->batteryRam();
    if (ram.empty())
        return;
    // Systems such as the Master System expose cartridge RAM for every game; a game that never
    // touched it should not leave an empty save file behind.
    const auto path = userFile("saves", ".sav");
    std::error_code ec;
    if (std::all_of(ram.begin(), ram.end(), [](std::uint8_t b) { return b == 0; }) && !std::filesystem::exists(path, ec))
        return;
    if (!emu::writeFile(path, ram))
        SDL_Log("could not write battery save");
}

void App::saveStateSlot()
{
    if (!system_)
        return;
    const auto data = emu::saveSystemState(*system_);
    if (emu::writeFile(userFile("states", ".state" + std::to_string(stateSlot_)), data))
        notify("Saved state to slot " + std::to_string(stateSlot_));
    else
        notify("Could not write save state");
}

void App::loadStateSlot()
{
    if (!system_)
        return;
    auto data = emu::readFile(userFile("states", ".state" + std::to_string(stateSlot_)));
    if (!data) {
        notify("Slot " + std::to_string(stateSlot_) + " is empty");
        return;
    }
    try {
        emu::loadSystemState(*system_, *data);
        audio_.clear();
        ++tick_;
        notify("Loaded state from slot " + std::to_string(stateSlot_));
    } catch (const emu::StateError& e) {
        notify(std::string("Load failed: ") + e.what());
    }
}

void App::loadSettings()
{
    settings_.load(userDir_ / "settings.ini");
    hotkeys_.load(settings_);
    integerScale_ = settings_.getBool("view.integer_scale", integerScale_);
    keepAspect_ = settings_.getBool("view.keep_aspect", keepAspect_);
    showStats_ = settings_.getBool("view.statistics", showStats_);
    rewindEnabled_ = settings_.getBool("rewind.enabled", rewindEnabled_);
    rewindMegabytes_ = std::clamp(settings_.getInt("rewind.megabytes", rewindMegabytes_), 1, 4096);
    rewind_.setCapacity(static_cast<std::size_t>(rewindMegabytes_) << 20);
    fastForwardSpeed_ =
        std::clamp(settings_.getInt("fast_forward.speed", fastForwardSpeed_), 0, static_cast<int>(kFastForwardSpeeds.size()) - 1);
    for (const auto& folder : settings_.getList("library.folders"))
        library_.folders().push_back(emu::pathFromUtf8(folder));
    recent_ = settings_.getList("recent");
}

void App::saveSettings()
{
    hotkeys_.save(settings_);
    if (descriptor_)
        input_.save(settings_, descriptor_->id);
    settings_.setBool("view.integer_scale", integerScale_);
    settings_.setBool("view.keep_aspect", keepAspect_);
    settings_.setBool("view.statistics", showStats_);
    settings_.setBool("rewind.enabled", rewindEnabled_);
    settings_.setInt("rewind.megabytes", rewindMegabytes_);
    settings_.setInt("fast_forward.speed", fastForwardSpeed_);
    std::vector<std::string> folders;
    for (const auto& f : library_.folders())
        folders.push_back(emu::pathToUtf8(f));
    settings_.setList("library.folders", folders);
    settings_.setList("recent", recent_);
    if (!userDir_.empty() && !settings_.save())
        SDL_Log("could not write settings");
}

void App::addRecent(const fs::path& path)
{
    std::error_code ec;
    const std::string p = emu::pathToUtf8(fs::absolute(path, ec));
    recent_.erase(std::remove(recent_.begin(), recent_.end(), p), recent_.end());
    recent_.insert(recent_.begin(), p);
    if (recent_.size() > kMaxRecent)
        recent_.resize(kMaxRecent);
    saveSettings();
}

void App::takeScreenshot()
{
    if (!system_)
        return;
    const emu::FrameView frame = system_->frame();
    if (!frame.pixels)
        return;

    SDL_Time now = 0;
    SDL_DateTime t{};
    SDL_GetCurrentTime(&now);
    SDL_TimeToDateTime(now, &t, true);
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
    const std::string stem = romPath_.empty() ? descriptor_->id : emu::pathToUtf8(romPath_.stem());

    const fs::path dir = userDir_ / "screenshots";
    fs::path path = dir / emu::pathFromUtf8(stem + "_" + stamp + ".png");
    std::error_code ec;
    for (int n = 2; fs::exists(path, ec); ++n)
        path = dir / emu::pathFromUtf8(stem + "_" + stamp + "_" + std::to_string(n) + ".png");

    if (emu::writePng(path, frame))
        notify("Screenshot: " + emu::pathToUtf8(path.filename()));
    else
        notify("Could not write screenshot");
}

// =====================================================================================
// Main loop
// =====================================================================================

int App::run(const LaunchOptions& options)
{
    if (!options.romPath.empty()) {
        openRom(emu::pathFromUtf8(options.romPath), options.systemId);
    } else if (!options.systemId.empty()) {
        if (const auto* d = registry_.find(options.systemId); d && d->romOptional)
            startSystem(*d, {}, {});
        else
            notify("System '" + options.systemId + "' cannot start without a ROM");
    }
    updateTitle();

    std::uint64_t last = SDL_GetTicksNS();
    while (running_) {
        SDL_Event event;
        while (SDL_PollEvent(&event))
            handleEvent(event);

        {
            std::vector<std::pair<DialogKind, std::string>> picked;
            {
                std::lock_guard lock(dialogMutex_);
                picked.swap(dialogResults_);
            }
            for (const auto& [kind, path] : picked) {
                if (kind == DialogKind::OpenRom) {
                    openRom(emu::pathFromUtf8(path));
                } else {
                    library_.folders().push_back(emu::pathFromUtf8(path));
                    library_.rescan();
                    saveSettings();
                }
            }
        }
        library_.poll();

        const std::uint64_t now = SDL_GetTicksNS();
        const double elapsed = static_cast<double>(now - last) / 1e9;
        last = now;

        if (system_ && !paused_)
            stepEmulation(elapsed);
        else
            fastForwarding_ = rewinding_ = false;

        // Draw: game first (in pixels), then the UI (in window coordinates).
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const float menuHeight = drawMenuBar();
        drawWindows();
        drawNotifications();
        ImGui::Render();
        runDebuggerCommands(); // after the UI, so the next frame shows the result

        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        const ImGuiIO& io = ImGui::GetIO();
        drawGame(menuHeight * io.DisplayFramebufferScale.y);
        SDL_SetRenderScale(renderer_, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
        SDL_RenderPresent(renderer_);

        // Without working vsync (or while minimised) nothing throttles the loop.
        if (!vsync_ || (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED))
            SDL_Delay(1);
    }
    return 0;
}

void App::handleEvent(const SDL_Event& event)
{
    input_.handleEvent(event); // gamepad hot-plug

    // Remapping: the next key / button goes to the binding being edited, not to the UI.
    if (hotkeyCapture_ && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
                           event.type == SDL_EVENT_TEXT_INPUT)) {
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && !isModifierKey(event.key.scancode)) {
            if (event.key.scancode != SDL_SCANCODE_ESCAPE) {
                hotkeys_.setBinding(*hotkeyCapture_, Hotkeys::chordFromEvent(event.key));
                saveSettings();
            }
            hotkeyCapture_.reset();
        }
        return;
    }
    bool changed = false;
    if (input_.handleCapture(event, changed)) {
        if (changed)
            saveSettings();
        return;
    }

    ImGui_ImplSDL3_ProcessEvent(&event);

    switch (event.type) {
    case SDL_EVENT_QUIT:
        running_ = false;
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (event.window.windowID == SDL_GetWindowID(window_))
            running_ = false;
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        updateVsyncLock();
        break;
    case SDL_EVENT_MOUSE_MOTION:
        // Analogue controls (paddles) follow the mouse while it is over the game, not the UI.
        if (system_ && !ImGui::GetIO().WantCaptureMouse)
            input_.addMouseMotion(event.motion.xrel);
        break;
    case SDL_EVENT_DROP_FILE:
        if (event.drop.data)
            openRom(emu::pathFromUtf8(event.drop.data));
        break;
    case SDL_EVENT_KEY_DOWN:
        if (hotkeysEnabled())
            if (const auto action = hotkeys_.match(event.key)) {
                // Frame stepping repeats while the key is held; everything else fires once.
                const bool repeats = *action == Action::FrameAdvance || *action == Action::FrameBack;
                if (!event.key.repeat || repeats)
                    handleHotkey(*action);
            }
        break;
    default:
        break;
    }
}

bool App::hotkeysEnabled() const
{
    return !ImGui::GetIO().WantCaptureKeyboard && !input_.capturing() && !hotkeyCapture_;
}

void App::handleHotkey(Action action)
{
    switch (action) {
    case Action::OpenRom: showOpenDialog(); break;
    case Action::Library: showLibrary_ = !showLibrary_; break;
    case Action::Pause:
        if (system_) {
            setPaused(!paused_);
            if (paused_)
                if (auto* dbg = system_->debugger())
                    dbg->control().cancelRunTo();
        }
        break;
    case Action::FrameAdvance:
        if (system_) {
            if (!paused_)
                setPaused(true);
            else
                runOneFrame();
        }
        break;
    case Action::FrameBack:
        if (system_) {
            if (!paused_)
                setPaused(true);
            if (!rewindEnabled_)
                notify("Rewind is disabled (Emulation > Rewind)");
            else if (!rewindStep())
                notify("No earlier frames");
        }
        break;
    case Action::ToggleFastForward:
        fastForwardToggled_ = !fastForwardToggled_;
        notify(fastForwardToggled_ ? "Fast-forward " + speedLabel(kFastForwardSpeeds[static_cast<std::size_t>(fastForwardSpeed_)])
                                   : std::string("Normal speed"));
        break;
    case Action::Reset: reset(false); break;
    case Action::PowerCycle: reset(true); break;
    case Action::SaveState: saveStateSlot(); break;
    case Action::LoadState: loadStateSlot(); break;
    case Action::NextSlot:
    case Action::PreviousSlot:
        stateSlot_ = (stateSlot_ + (action == Action::PreviousSlot ? 9 : 1)) % 10;
        notify("State slot " + std::to_string(stateSlot_));
        break;
    case Action::Screenshot: takeScreenshot(); break;
    case Action::Fullscreen:
        SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN));
        break;
    case Action::Debugger: debugger_.showDebugger = !debugger_.showDebugger; break;
    case Action::Rewind:
    case Action::FastForward:
    case Action::Count: break; // held actions are polled in stepEmulation()
    }
}

void App::updateVsyncLock()
{
    vsyncLocked_ = false;
    if (!vsync_ || !system_)
        return;
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    if (!mode || mode->refresh_rate <= 0.0f)
        return;
    // Close enough that the ±0.5% audio rate control absorbs the difference.
    const double fps = system_->info().video.fps;
    vsyncLocked_ = std::abs(mode->refresh_rate - fps) / fps < 0.005;
}

void App::stepEmulation(double seconds)
{
    const bool keys = hotkeysEnabled();
    const bool rewind = rewindEnabled_ && keys && hotkeys_.held(Action::Rewind);
    const bool fast = !rewind && (fastForwardToggled_ || (keys && hotkeys_.held(Action::FastForward)));
    if (rewind != rewinding_ || fast != fastForwarding_)
        audio_.clear(); // drop sound queued at the old speed / direction
    rewinding_ = rewind;
    fastForwarding_ = fast;
    const int speed = fast ? kFastForwardSpeeds[static_cast<std::size_t>(fastForwardSpeed_)] : 1;

    int frames = 0;
    if (speed == 0) {
        // As fast as possible: fill most of a display refresh with emulation.
        const std::uint64_t deadline = SDL_GetTicksNS() + kUnlimitedBudgetNs;
        while (SDL_GetTicksNS() < deadline && frames < 1000 && !paused_) {
            runOneFrame();
            ++frames;
        }
        accumulator_ = 0.0;
    } else {
        const double frameTime = 1.0 / system_->info().video.fps / speed;

        // With the monitor running at the system's rate, treat each refresh as exactly one
        // frame: this avoids the occasional doubled / dropped frame a pure clock-based loop
        // produces. Large deviations (window dragged, minimised) fall through to the clock.
        double step = seconds;
        if (speed == 1 && vsyncLocked_ && std::abs(step - frameTime) < frameTime * 0.25)
            step = frameTime;

        accumulator_ += step;
        const int maxFrames = kMaxCatchUpFrames * speed;
        while (accumulator_ >= frameTime && frames < maxFrames && !paused_) {
            if (rewinding_) {
                if (!rewindStep()) {
                    accumulator_ = 0.0; // reached the oldest state: stay there
                    break;
                }
            } else {
                runOneFrame();
            }
            accumulator_ -= frameTime;
            ++frames;
        }
        if (frames == maxFrames)
            accumulator_ = 0.0; // too far behind: skip ahead instead of catching up
    }

    statsTimer_ += seconds;
    statsFrames_ += frames;
    if (statsTimer_ >= 0.5) {
        emulatedFps_ = statsFrames_ / statsTimer_;
        statsTimer_ = 0.0;
        statsFrames_ = 0;
    }
}

void App::runOneFrame()
{
    if (rewindEnabled_) {
        rewind_.push(emu::saveSystemState(*system_));
        rewindPrimed_ = false;
    }

    const bool keyboard = !ImGui::GetIO().WantCaptureKeyboard && !input_.capturing() && !hotkeyCapture_;
    const int ports = system_->info().input.ports;
    for (int port = 0; port < ports; ++port)
        system_->setInput(port, input_.poll(port, keyboard));

    system_->runFrame();
    ++tick_;
    drainAudio(!fastForwarding_ && !paused_);
    checkBreak();
}

// One step back in time: restores the state from before the previous frame and runs that
// frame again, so the picture matches the state.
bool App::rewindStep()
{
    if (!rewindPrimed_ && rewind_.size() > 1)
        rewind_.pop(rewindScratch_); // the state before the frame currently shown
    if (!rewind_.pop(rewindScratch_))
        return false;
    rewindPrimed_ = true;
    try {
        emu::loadSystemState(*system_, rewindScratch_);
    } catch (const emu::StateError& e) {
        rewind_.clear();
        notify(std::string("Rewind failed: ") + e.what());
        return false;
    }
    emu::IDebugger* dbg = system_->debugger();
    if (dbg)
        dbg->control().setSuspended(true); // replaying, not running: no breakpoints
    system_->runFrame();
    if (dbg) {
        dbg->control().setSuspended(false);
        dbg->control().takeBreak();
    }
    ++tick_;
    drainAudio(false);
    return true;
}

void App::drainAudio(bool play)
{
    while (const std::size_t n = system_->readAudio(audioScratch_))
        if (play)
            audio_.push({audioScratch_.data(), n});
}

bool App::checkBreak()
{
    emu::IDebugger* dbg = system_ ? system_->debugger() : nullptr;
    if (!dbg)
        return false;
    const auto event = dbg->control().takeBreak();
    if (!event)
        return false;

    setPaused(true);
    std::string text;
    switch (event->reason) {
    case emu::BreakEvent::Reason::Breakpoint: text = "Breakpoint at " + formatAddress(*dbg, event->pc); break;
    case emu::BreakEvent::Reason::RunTo: text = "Stopped at " + formatAddress(*dbg, event->pc); break;
    case emu::BreakEvent::Reason::Watchpoint:
        text = std::string(event->write ? "Write to " : "Read from ") + formatAddress(*dbg, event->address) +
               " by instruction at " + formatAddress(*dbg, event->instructionPc);
        break;
    }
    debugger_.onStopped(text);
    notify(text);
    return true;
}

void App::runDebuggerCommands()
{
    auto commands = std::move(debuggerCommands_);
    debuggerCommands_.clear();
    emu::IDebugger* dbg = system_ ? system_->debugger() : nullptr;
    if (!dbg)
        return;

    using Type = DebuggerUi::CommandType;
    for (const auto& command : commands) {
        switch (command.type) {
        case Type::Continue: setPaused(false); break;
        case Type::Pause:
            setPaused(true);
            dbg->control().cancelRunTo();
            debugger_.onStopped("Paused");
            break;
        case Type::StepInto:
            if (paused_) {
                dbg->stepInstruction();
                ++tick_;
                drainAudio(false);
                debugger_.onStopped("Stepped");
            }
            break;
        case Type::StepOver:
            if (paused_) {
                const std::uint32_t pc = dbg->programCounter();
                const emu::Instruction ins = dbg->disassemble(pc);
                if (ins.isCall) {
                    // Run until the instruction after the call (the subroutine may hit
                    // breakpoints on the way).
                    const auto size = dbg->memoryRegions().empty() ? 0x10000u : dbg->memoryRegions()[0].size;
                    dbg->control().runTo((pc + static_cast<std::uint32_t>(ins.length)) % size);
                    setPaused(false);
                } else {
                    dbg->stepInstruction();
                    ++tick_;
                    drainAudio(false);
                    debugger_.onStopped("Stepped");
                }
            }
            break;
        case Type::RunFrame:
            if (paused_) {
                runOneFrame();
                if (paused_) // not stopped by a breakpoint
                    debugger_.onStopped("Ran one frame");
            }
            break;
        case Type::RunTo:
            dbg->control().runTo(command.address);
            setPaused(false);
            break;
        }
    }
}

// =====================================================================================
// Drawing
// =====================================================================================

void App::drawGame(float topInset)
{
    if (!system_)
        return;

    const emu::FrameView frame = system_->frame();
    if (!frame.pixels || frame.width <= 0 || frame.height <= 0)
        return;

    if (!texture_ || textureW_ != frame.width || textureH_ != frame.height) {
        if (texture_)
            SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, frame.width,
                                     frame.height);
        if (!texture_)
            return;
        SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_NEAREST);
        textureW_ = frame.width;
        textureH_ = frame.height;
    }
    SDL_UpdateTexture(texture_, nullptr, frame.pixels, frame.pitch * static_cast<int>(sizeof(emu::Pixel)));

    int outW = 0, outH = 0;
    SDL_GetCurrentRenderOutputSize(renderer_, &outW, &outH);
    const float areaW = static_cast<float>(outW);
    const float areaH = static_cast<float>(outH) - topInset;
    if (areaW <= 0 || areaH <= 0)
        return;

    const double pixelAspect = keepAspect_ ? system_->info().video.pixelAspect : 1.0;
    const float srcW = static_cast<float>(frame.width * pixelAspect);
    const float srcH = static_cast<float>(frame.height);
    float scale = std::min(areaW / srcW, areaH / srcH);
    if (integerScale_ && scale >= 1.0f)
        scale = std::floor(scale);

    SDL_FRect dst;
    dst.w = srcW * scale;
    dst.h = srcH * scale;
    dst.x = std::floor((areaW - dst.w) / 2);
    dst.y = std::floor(topInset + (areaH - dst.h) / 2);
    SDL_RenderTexture(renderer_, texture_, nullptr, &dst);
}

std::string App::shortcut(Action action) const
{
    const KeyChord& chord = hotkeys_.binding(action);
    return chord.key == SDL_SCANCODE_UNKNOWN ? std::string() : Hotkeys::describe(chord);
}

float App::drawMenuBar()
{
    if (!ImGui::BeginMainMenuBar())
        return 0.0f;

    const auto item = [&](const char* label, Action action, bool selected = false, bool enabled = true) {
        const std::string keys = shortcut(action);
        return ImGui::MenuItem(label, keys.empty() ? nullptr : keys.c_str(), selected, enabled);
    };

    if (ImGui::BeginMenu("File")) {
        if (item("Open ROM...", Action::OpenRom))
            showOpenDialog();
        if (ImGui::BeginMenu("Open recent", !recent_.empty())) {
            std::optional<std::string> open;
            for (const auto& path : recent_)
                if (ImGui::MenuItem(emu::pathToUtf8(emu::pathFromUtf8(path).filename()).c_str()))
                    open = path;
                else
                    ImGui::SetItemTooltip("%s", path.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Clear list")) {
                recent_.clear();
                saveSettings();
            }
            ImGui::EndMenu();
            if (open)
                openRom(emu::pathFromUtf8(*open));
        }
        if (item("ROM library", Action::Library, showLibrary_))
            showLibrary_ = !showLibrary_;
        if (ImGui::BeginMenu("Start without ROM")) {
            for (const auto& d : registry_.all())
                if (d.romOptional && ImGui::MenuItem(d.name.c_str()))
                    startSystem(d, {}, {});
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Close", nullptr, false, system_ != nullptr))
            closeSystem();
        ImGui::Separator();
        if (item("Screenshot", Action::Screenshot, false, system_ != nullptr))
            takeScreenshot();
        if (ImGui::MenuItem("Open screenshots folder")) {
            std::error_code ec;
            fs::create_directories(userDir_ / "screenshots", ec);
            SDL_OpenURL(("file:///" + emu::pathToUtf8(userDir_ / "screenshots")).c_str());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Exit"))
            running_ = false;
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Emulation", system_ != nullptr)) {
        if (item("Pause", Action::Pause, paused_))
            handleHotkey(Action::Pause);
        if (item("Frame advance", Action::FrameAdvance, false, paused_))
            handleHotkey(Action::FrameAdvance);
        if (item("Frame back", Action::FrameBack, false, paused_ && rewindEnabled_))
            handleHotkey(Action::FrameBack);
        ImGui::Separator();
        if (item("Reset", Action::Reset))
            reset(false);
        if (item("Power cycle", Action::PowerCycle))
            reset(true);
        ImGui::Separator();
        if (item("Save state", Action::SaveState))
            saveStateSlot();
        if (item("Load state", Action::LoadState))
            loadStateSlot();
        if (ImGui::BeginMenu("State slot")) {
            for (int i = 0; i < 10; ++i)
                if (ImGui::MenuItem(("Slot " + std::to_string(i)).c_str(), nullptr, stateSlot_ == i))
                    stateSlot_ = i;
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::BeginMenu("Rewind")) {
            if (ImGui::MenuItem("Enabled", shortcut(Action::Rewind).c_str(), &rewindEnabled_)) {
                rewind_.clear();
                saveSettings();
            }
            ImGui::SeparatorText("History size");
            for (int mb : kRewindSizes)
                if (ImGui::MenuItem((std::to_string(mb) + " MB").c_str(), nullptr, rewindMegabytes_ == mb)) {
                    rewindMegabytes_ = mb;
                    rewind_.setCapacity(static_cast<std::size_t>(mb) << 20);
                    saveSettings();
                }
            ImGui::Separator();
            const double fps = system_->info().video.fps;
            ImGui::TextDisabled("Holding %.1f s (%zu frames, %.1f MB)", static_cast<double>(rewind_.size()) / fps,
                                rewind_.size(), static_cast<double>(rewind_.memoryUsed()) / (1 << 20));
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Fast-forward")) {
            if (item("Toggle", Action::ToggleFastForward, fastForwardToggled_))
                fastForwardToggled_ = !fastForwardToggled_;
            ImGui::TextDisabled("Hold %s for fast-forward", shortcut(Action::FastForward).c_str());
            ImGui::SeparatorText("Speed");
            for (int i = 0; i < static_cast<int>(kFastForwardSpeeds.size()); ++i)
                if (ImGui::MenuItem(speedLabel(kFastForwardSpeeds[static_cast<std::size_t>(i)]).c_str(), nullptr,
                                    fastForwardSpeed_ == i)) {
                    fastForwardSpeed_ = i;
                    saveSettings();
                }
            ImGui::EndMenu();
        }
        drawOptionsMenu();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View")) {
        bool fullscreen = SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN;
        if (ImGui::MenuItem("Fullscreen", shortcut(Action::Fullscreen).c_str(), &fullscreen))
            SDL_SetWindowFullscreen(window_, fullscreen);
        if (ImGui::MenuItem("Integer scaling", nullptr, &integerScale_))
            saveSettings();
        if (ImGui::MenuItem("Correct pixel aspect ratio", nullptr, &keepAspect_))
            saveSettings();
        ImGui::Separator();
        if (ImGui::MenuItem("Statistics", nullptr, &showStats_))
            saveSettings();
        ImGui::MenuItem("ImGui demo", nullptr, &showImGuiDemo_);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Debug")) {
        if (item("Debugger", Action::Debugger, debugger_.showDebugger))
            debugger_.showDebugger = !debugger_.showDebugger;
        ImGui::MenuItem("Memory", nullptr, &debugger_.showMemory);
        ImGui::MenuItem("Viewers", nullptr, &debugger_.showViewers);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Settings")) {
        ImGui::MenuItem("Controls and hotkeys...", nullptr, &showControls_);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Help")) {
        ImGui::MenuItem("Controls", nullptr, &showControls_);
        ImGui::MenuItem("About", nullptr, &showAbout_);
        ImGui::EndMenu();
    }

    const char* status = nullptr;
    std::string fastText;
    if (paused_)
        status = "PAUSED";
    else if (rewinding_)
        status = "REWIND";
    else if (fastForwarding_) {
        fastText = "FAST " + speedLabel(kFastForwardSpeeds[static_cast<std::size_t>(fastForwardSpeed_)]);
        status = fastText.c_str();
    }
    if (status) {
        ImGui::Separator();
        ImGui::TextDisabled("%s", status);
    }

    const float height = ImGui::GetWindowSize().y;
    ImGui::EndMainMenuBar();
    return height;
}

void App::drawOptionsMenu()
{
    const auto& options = system_->info().options;
    if (options.empty())
        return;
    ImGui::Separator();
    for (const auto& option : options) {
        if (!ImGui::BeginMenu(option.name.c_str()))
            continue;
        if (!option.description.empty())
            ImGui::TextDisabled("%s", option.description.c_str());
        const int current = system_->getOption(option.id);
        for (int c = 0; c < static_cast<int>(option.choices.size()); ++c) {
            const std::string label = option.choices[static_cast<std::size_t>(c)] +
                                      (c == option.defaultChoice ? "  (default)" : "");
            if (ImGui::MenuItem(label.c_str(), nullptr, current == c)) {
                system_->setOption(option.id, c);
                settings_.setInt("option." + descriptor_->id + "." + option.id, c);
                saveSettings();
                notify(option.name + ": " + option.choices[static_cast<std::size_t>(c)]);
            }
        }
        ImGui::EndMenu();
    }
}

void App::drawWindows()
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    if (!system_) {
        const char* hint = "Open a ROM with Ctrl+O, pick one from the library (Ctrl+L), or drop a file here";
        const ImVec2 size = ImGui::CalcTextSize(hint);
        ImGui::GetForegroundDrawList()->AddText(
            ImVec2(viewport->Pos.x + (viewport->Size.x - size.x) / 2, viewport->Pos.y + (viewport->Size.y - size.y) / 2),
            IM_COL32(200, 200, 200, 255), hint);
    }

    if (showStats_) {
        ImGui::SetNextWindowBgAlpha(0.6f);
        if (ImGui::Begin("Statistics", &showStats_, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("UI:          %.1f fps", ImGui::GetIO().Framerate);
            if (system_) {
                ImGui::Text("Emulation:   %.2f fps (target %.2f)", emulatedFps_, system_->info().video.fps);
                ImGui::Text("Audio queue: %.1f ms", audio_.queuedMs());
                ImGui::Text("Rate ratio:  %.4f", audio_.rateRatio());
                ImGui::Text("Rewind:      %zu frames, %.1f MB", rewind_.size(),
                            static_cast<double>(rewind_.memoryUsed()) / (1 << 20));
            }
            ImGui::Text("VSync:       %s%s", vsync_ ? "on" : "off", vsyncLocked_ ? " (locked to display)" : "");
            ImGui::Text("Gamepads:    %zu", input_.gamepadCount());
        }
        ImGui::End();
    }

    if (showControls_)
        drawControlsWindow();
    if (showLibrary_)
        drawLibraryWindow();

    if (showAbout_) {
        if (ImGui::Begin("About", &showAbout_, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Multi-platform emulator");
            ImGui::Separator();
            ImGui::TextUnformatted("Systems:");
            for (const auto& d : registry_.all())
                ImGui::BulletText("%s (%s)", d.name.c_str(), d.id.c_str());
            ImGui::Separator();
            ImGui::Text("User data: %s", emu::pathToUtf8(userDir_).c_str());
        }
        ImGui::End();
    }

    debugger_.draw(system_ ? system_->debugger() : nullptr, paused_, tick_, debuggerCommands_);

    if (showImGuiDemo_)
        ImGui::ShowDemoWindow(&showImGuiDemo_);
}

void App::drawControlsWindow()
{
    ImGui::SetNextWindowPos(ImVec2(80, 60), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(520, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Controls", &showControls_)) {
        ImGui::End();
        return;
    }
    if (!ImGui::BeginTabBar("controls")) {
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabItem("Controller")) {
        if (!system_) {
            ImGui::TextDisabled("Start a system to change its controls.");
        } else {
            ImGui::TextWrapped("%s: click a binding, then press a key or gamepad button (Esc cancels). "
                               "Right-click clears it. Port 1 uses the keyboard and the first gamepad; "
                               "further ports use further gamepads with the same gamepad bindings.",
                               descriptor_->name.c_str());
            if (ImGui::BeginTable("bindings", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Button");
                ImGui::TableSetupColumn("Keyboard");
                ImGui::TableSetupColumn("Gamepad");
                ImGui::TableHeadersRow();
                const auto& buttons = input_.layout().buttons;
                for (std::size_t i = 0; i < buttons.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(buttons[i].name.c_str());
                    InputMapper::Binding binding = input_.bindings()[i];

                    ImGui::TableNextColumn();
                    const bool key = input_.capturing(i, InputMapper::CaptureDevice::Keyboard);
                    if (ImGui::Button(key ? "press a key..." : (InputMapper::describeKey(binding) + "##key").c_str(),
                                      ImVec2(-1, 0)))
                        input_.beginCapture(i, InputMapper::CaptureDevice::Keyboard);
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        binding.key = SDL_SCANCODE_UNKNOWN;
                        input_.setBinding(i, binding);
                        saveSettings();
                    }

                    ImGui::TableNextColumn();
                    const bool pad = input_.capturing(i, InputMapper::CaptureDevice::Gamepad);
                    if (ImGui::Button(pad ? "press a button..." : (InputMapper::describePad(binding) + "##pad").c_str(),
                                      ImVec2(-1, 0)))
                        input_.beginCapture(i, InputMapper::CaptureDevice::Gamepad);
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        binding.padButton = SDL_GAMEPAD_BUTTON_INVALID;
                        binding.padAxis = SDL_GAMEPAD_AXIS_INVALID;
                        binding.axisDirection = 0;
                        input_.setBinding(i, binding);
                        saveSettings();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Reset to defaults")) {
                input_.resetToDefaults();
                saveSettings();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Gamepads connected: %zu", input_.gamepadCount());

            const auto& axes = input_.layout().axes;
            if (!axes.empty()) {
                ImGui::Separator();
                std::string names;
                for (const auto& axis : axes)
                    names += (names.empty() ? "" : ", ") + axis.name;
                ImGui::TextWrapped("Analogue (%s): moving the mouse left and right over the game turns port 1's "
                                   "control. %s may also turn it with its buttons (see its options).",
                                   names.c_str(), descriptor_->name.c_str());
                int sensitivity = input_.mouseSensitivity();
                if (ImGui::SliderInt("Mouse sensitivity", &sensitivity, InputMapper::kMinMouseSensitivity,
                                     InputMapper::kMaxMouseSensitivity, "%d", ImGuiSliderFlags_Logarithmic)) {
                    input_.setMouseSensitivity(sensitivity);
                    saveSettings();
                }
            }
        }
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Hotkeys")) {
        ImGui::TextWrapped("Click a shortcut, then press the new key combination (Esc cancels). Right-click clears it.");
        if (ImGui::BeginTable("hotkeys", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Action");
            ImGui::TableSetupColumn("Shortcut");
            ImGui::TableHeadersRow();
            for (int i = 0; i < Hotkeys::kCount; ++i) {
                const auto action = static_cast<Action>(i);
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(Hotkeys::name(action));
                ImGui::TableNextColumn();
                const bool capturing = hotkeyCapture_ == action;
                const KeyChord chord = hotkeys_.binding(action);
                if (ImGui::Button(capturing ? "press keys..." : (Hotkeys::describe(chord) + "##k").c_str(), ImVec2(-1, 0)))
                    hotkeyCapture_ = action;
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    hotkeys_.setBinding(action, {});
                    saveSettings();
                }
                // Warn about keys the running system's controller also uses.
                if (system_ && chord.key != SDL_SCANCODE_UNKNOWN && !chord.ctrl && !chord.alt) {
                    for (std::size_t b = 0; b < input_.bindings().size(); ++b)
                        if (input_.bindings()[b].key == chord.key) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(1, 0.7f, 0.2f, 1), "also %s",
                                               input_.layout().buttons[b].name.c_str());
                        }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (ImGui::Button("Reset to defaults")) {
            hotkeys_.resetToDefaults();
            saveSettings();
        }
        ImGui::TextDisabled("While a debugger window has focus: F5 continue/pause, F10 step over,\n"
                            "F11 step into, F9 toggle breakpoint.");
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    ImGui::End();
}

void App::drawLibraryWindow()
{
    ImGui::SetNextWindowPos(ImVec2(100, 80), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(640, 460), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("ROM library", &showLibrary_)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("Add folder..."))
        showFolderDialog();
    ImGui::SameLine();
    ImGui::BeginDisabled(library_.scanning() || library_.folders().empty());
    if (ImGui::Button("Rescan"))
        library_.rescan();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "filter by name", libraryFilter_, sizeof libraryFilter_);

    if (ImGui::CollapsingHeader("Folders")) {
        for (std::size_t i = 0; i < library_.folders().size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("Remove")) {
                library_.folders().erase(library_.folders().begin() + static_cast<std::ptrdiff_t>(i));
                library_.rescan();
                saveSettings();
                ImGui::PopID();
                break;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(emu::pathToUtf8(library_.folders()[i]).c_str());
            ImGui::PopID();
        }
        if (library_.folders().empty())
            ImGui::TextDisabled("No folders yet: add the folders that contain your ROMs.");
    }

    if (library_.scanning())
        ImGui::TextDisabled("Scanning...");
    else
        ImGui::TextDisabled("%zu files. Double-click to play.", library_.entries().size());

    // Filter (case-insensitive substring) and sort.
    std::string filter = libraryFilter_;
    std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::vector<const RomLibrary::Entry*> rows;
    for (const auto& e : library_.entries()) {
        std::string name = e.name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (filter.empty() || name.find(filter) != std::string::npos)
            rows.push_back(&e);
    }

    const ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersOuter;
    if (ImGui::BeginTable("roms", 4, flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("System");
        ImGui::TableSetupColumn("Folder");
        ImGui::TableSetupColumn("Size");
        ImGui::TableHeadersRow();

        if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0) {
            const auto& spec = sort->Specs[0];
            const bool ascending = spec.SortDirection == ImGuiSortDirection_Ascending;
            std::stable_sort(rows.begin(), rows.end(), [&](const RomLibrary::Entry* a, const RomLibrary::Entry* b) {
                bool less;
                switch (spec.ColumnIndex) {
                case 1: less = a->systemName < b->systemName; break;
                case 2: less = a->folder < b->folder; break;
                case 3: less = a->size < b->size; break;
                default: less = a->name < b->name; break;
                }
                bool greater;
                switch (spec.ColumnIndex) {
                case 1: greater = b->systemName < a->systemName; break;
                case 2: greater = b->folder < a->folder; break;
                case 3: greater = b->size < a->size; break;
                default: greater = b->name < a->name; break;
                }
                return ascending ? less : greater;
            });
        }

        std::optional<fs::path> open;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const RomLibrary::Entry& e = *rows[static_cast<std::size_t>(r)];
                ImGui::PushID(r);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool current = system_ && romPath_ == e.path;
                if (ImGui::Selectable(e.name.c_str(), current,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick) &&
                    ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    open = e.path;
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.systemName.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.folder.c_str());
                ImGui::TableNextColumn();
                if (e.size >= 1024)
                    ImGui::Text("%llu KB", static_cast<unsigned long long>(e.size / 1024));
                else
                    ImGui::Text("%llu B", static_cast<unsigned long long>(e.size));
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
        if (open)
            openRom(*open);
    }
    ImGui::End();
}

void App::notify(std::string message)
{
    SDL_Log("%s", message.c_str());
    notifications_.push_back({std::move(message), SDL_GetTicksNS() + kNotificationNs});
    while (notifications_.size() > 5)
        notifications_.pop_front();
}

void App::drawNotifications()
{
    const std::uint64_t now = SDL_GetTicksNS();
    while (!notifications_.empty() && notifications_.front().expiresNs < now)
        notifications_.pop_front();

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float pad = ImGui::GetStyle().WindowPadding.x;
    float y = viewport->Pos.y + viewport->Size.y - pad;
    for (auto it = notifications_.rbegin(); it != notifications_.rend(); ++it) {
        const ImVec2 size = ImGui::CalcTextSize(it->text.c_str());
        y -= size.y + pad;
        const ImVec2 min(viewport->Pos.x + pad, y);
        const ImVec2 max(min.x + size.x + pad, y + size.y + pad / 2);
        draw->AddRectFilled(min, max, IM_COL32(0, 0, 0, 180), 4.0f);
        draw->AddText(ImVec2(min.x + pad / 2, min.y + pad / 4), IM_COL32(255, 255, 255, 255), it->text.c_str());
    }
}

void App::updateTitle()
{
    std::string title = kAppName;
    if (descriptor_) {
        title += " - ";
        title += romPath_.empty() ? std::string("(no ROM)") : emu::pathToUtf8(romPath_.filename());
        title += " [" + descriptor_->name + "]";
    }
    SDL_SetWindowTitle(window_, title.c_str());
}

// =====================================================================================
// File dialogs
// =====================================================================================

void App::showOpenDialog()
{
    SDL_ShowOpenFileDialog(&App::onOpenDialogResult, this, window_, dialogFilters_.data(),
                           static_cast<int>(dialogFilters_.size()), nullptr, false);
}

void App::showFolderDialog()
{
    SDL_ShowOpenFolderDialog(&App::onFolderDialogResult, this, window_, nullptr, false);
}

void SDLCALL App::onOpenDialogResult(void* userdata, const char* const* files, int)
{
    if (!files) {
        SDL_Log("file dialog failed: %s", SDL_GetError());
        return;
    }
    if (!files[0])
        return; // cancelled
    auto* app = static_cast<App*>(userdata);
    std::lock_guard lock(app->dialogMutex_);
    app->dialogResults_.emplace_back(DialogKind::OpenRom, files[0]);
}

void SDLCALL App::onFolderDialogResult(void* userdata, const char* const* files, int)
{
    if (!files) {
        SDL_Log("folder dialog failed: %s", SDL_GetError());
        return;
    }
    if (!files[0])
        return;
    auto* app = static_cast<App*>(userdata);
    std::lock_guard lock(app->dialogMutex_);
    app->dialogResults_.emplace_back(DialogKind::LibraryFolder, files[0]);
}

} // namespace frontend
