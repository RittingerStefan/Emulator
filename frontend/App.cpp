#include "App.h"

#include "emu/StateFile.h"
#include "emu/Util.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <cmath>
#include <random>

namespace frontend {

namespace fs = std::filesystem;

namespace {

constexpr const char* kAppName = "Emulator";
constexpr std::uint64_t kNotificationNs = 2'500'000'000ull;
constexpr int kMaxCatchUpFrames = 4;

} // namespace

// =====================================================================================
// Construction
// =====================================================================================

App::App(SDL_Window* window, SDL_Renderer* renderer) : window_(window), renderer_(renderer)
{
    emu::registerAllSystems(registry_);

    if (char* pref = SDL_GetPrefPath("Licenta", kAppName)) {
        userDir_ = emu::pathFromUtf8(pref);
        SDL_free(pref);
    }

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
}

App::~App()
{
    closeSystem();
    if (texture_)
        SDL_DestroyTexture(texture_);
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
    return startSystem(*descriptor, std::move(*rom), path);
}

bool App::startSystem(const emu::SystemDescriptor& descriptor, std::vector<std::uint8_t> rom, const fs::path& romPath)
{
    if (rom.empty() && !descriptor.romOptional) {
        notify(descriptor.name + " needs a ROM");
        return false;
    }

    auto system = descriptor.create();

    // Options chosen earlier in this session for this system (set before loading so they
    // already apply at power-on).
    if (auto it = optionChoices_.find(descriptor.id); it != optionChoices_.end())
        for (const auto& [id, choice] : it->second)
            system->setOption(id, choice);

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

    const emu::SystemInfo& info = system_->info();
    input_.setLayout(info.input);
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
    updateTitle();
}

void App::reset(bool hard)
{
    if (!system_)
        return;
    system_->reset(hard);
    audio_.clear();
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
    if (!ram.empty() && !emu::writeFile(userFile("saves", ".sav"), ram))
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
        notify("Loaded state from slot " + std::to_string(stateSlot_));
    } catch (const emu::StateError& e) {
        notify(std::string("Load failed: ") + e.what());
    }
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
            std::optional<std::string> picked;
            {
                std::lock_guard lock(dialogMutex_);
                picked.swap(dialogResult_);
            }
            if (picked)
                openRom(emu::pathFromUtf8(*picked));
        }

        const std::uint64_t now = SDL_GetTicksNS();
        const double elapsed = static_cast<double>(now - last) / 1e9;
        last = now;

        if (system_ && !paused_)
            stepEmulation(elapsed);

        // Draw: game first (in pixels), then the UI (in window coordinates).
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const float menuHeight = drawMenuBar();
        drawWindows();
        drawNotifications();
        ImGui::Render();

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
    ImGui_ImplSDL3_ProcessEvent(&event);
    input_.handleEvent(event);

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
    case SDL_EVENT_DROP_FILE:
        if (event.drop.data)
            openRom(emu::pathFromUtf8(event.drop.data));
        break;
    case SDL_EVENT_KEY_DOWN:
        if (!event.key.repeat && !ImGui::GetIO().WantCaptureKeyboard)
            handleHotkey(event.key);
        break;
    default:
        break;
    }
}

void App::handleHotkey(const SDL_KeyboardEvent& key)
{
    const bool ctrl = key.mod & SDL_KMOD_CTRL;
    const bool shift = key.mod & SDL_KMOD_SHIFT;
    switch (key.scancode) {
    case SDL_SCANCODE_O:
        if (ctrl)
            showOpenDialog();
        break;
    case SDL_SCANCODE_ESCAPE:
        if (system_)
            setPaused(!paused_);
        break;
    case SDL_SCANCODE_F3:
        reset(shift);
        break;
    case SDL_SCANCODE_F5:
        saveStateSlot();
        break;
    case SDL_SCANCODE_F6:
        stateSlot_ = (stateSlot_ + (shift ? 9 : 1)) % 10;
        notify("State slot " + std::to_string(stateSlot_));
        break;
    case SDL_SCANCODE_F7:
        loadStateSlot();
        break;
    case SDL_SCANCODE_F11:
        SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN));
        break;
    default:
        break;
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
    const double frameTime = 1.0 / system_->info().video.fps;

    // With the monitor running at the system's rate, treat each refresh as exactly one frame:
    // this avoids the occasional doubled / dropped frame a pure clock-based loop produces.
    // Large deviations (window dragged, minimised) fall through to the clock.
    if (vsyncLocked_ && std::abs(seconds - frameTime) < frameTime * 0.25)
        seconds = frameTime;

    accumulator_ += seconds;
    int frames = 0;
    while (accumulator_ >= frameTime && frames < kMaxCatchUpFrames) {
        runOneFrame();
        accumulator_ -= frameTime;
        ++frames;
    }
    if (frames == kMaxCatchUpFrames)
        accumulator_ = 0.0; // too far behind: skip ahead instead of fast-forwarding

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
    const bool keyboard = !ImGui::GetIO().WantCaptureKeyboard;
    const int ports = system_->info().input.ports;
    for (int port = 0; port < ports; ++port)
        system_->setInput(port, input_.poll(port, keyboard));

    system_->runFrame();

    while (const std::size_t n = system_->readAudio(audioScratch_))
        audio_.push({audioScratch_.data(), n});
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

float App::drawMenuBar()
{
    if (!ImGui::BeginMainMenuBar())
        return 0.0f;

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open ROM...", "Ctrl+O"))
            showOpenDialog();
        if (ImGui::BeginMenu("Start without ROM")) {
            for (const auto& d : registry_.all())
                if (d.romOptional && ImGui::MenuItem(d.name.c_str()))
                    startSystem(d, {}, {});
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Close", nullptr, false, system_ != nullptr))
            closeSystem();
        ImGui::Separator();
        if (ImGui::MenuItem("Exit"))
            running_ = false;
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Emulation", system_ != nullptr)) {
        if (ImGui::MenuItem("Pause", "Esc", paused_))
            setPaused(!paused_);
        if (ImGui::MenuItem("Reset", "F3"))
            reset(false);
        if (ImGui::MenuItem("Power cycle", "Shift+F3"))
            reset(true);
        ImGui::Separator();
        if (ImGui::MenuItem("Save state", "F5"))
            saveStateSlot();
        if (ImGui::MenuItem("Load state", "F7"))
            loadStateSlot();
        if (ImGui::BeginMenu("State slot")) {
            for (int i = 0; i < 10; ++i)
                if (ImGui::MenuItem(("Slot " + std::to_string(i)).c_str(), i == stateSlot_ ? "F6" : nullptr,
                                    stateSlot_ == i))
                    stateSlot_ = i;
            ImGui::EndMenu();
        }
        drawOptionsMenu();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View")) {
        bool fullscreen = SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN;
        if (ImGui::MenuItem("Fullscreen", "F11", &fullscreen))
            SDL_SetWindowFullscreen(window_, fullscreen);
        ImGui::MenuItem("Integer scaling", nullptr, &integerScale_);
        ImGui::MenuItem("Correct pixel aspect ratio", nullptr, &keepAspect_);
        ImGui::Separator();
        ImGui::MenuItem("Statistics", nullptr, &showStats_);
        ImGui::MenuItem("ImGui demo", nullptr, &showImGuiDemo_);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Help")) {
        ImGui::MenuItem("Controls", nullptr, &showControls_);
        ImGui::MenuItem("About", nullptr, &showAbout_);
        ImGui::EndMenu();
    }

    if (paused_) {
        ImGui::Separator();
        ImGui::TextDisabled("PAUSED");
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
                optionChoices_[descriptor_->id][option.id] = c;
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
        const char* hint = "Open a ROM with Ctrl+O, or drop a file onto this window";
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
            }
            ImGui::Text("VSync:       %s%s", vsync_ ? "on" : "off", vsyncLocked_ ? " (locked to display)" : "");
            ImGui::Text("Gamepads:    %zu", input_.gamepadCount());
        }
        ImGui::End();
    }

    if (showControls_) {
        if (ImGui::Begin("Controls", &showControls_, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (!system_) {
                ImGui::TextUnformatted("Start a system to see its controls.");
            } else if (ImGui::BeginTable("bindings", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Button");
                ImGui::TableSetupColumn("Bound to");
                ImGui::TableHeadersRow();
                const auto& buttons = input_.layout().buttons;
                for (std::size_t i = 0; i < buttons.size(); ++i) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(buttons[i].name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(InputMapper::describe(input_.bindings()[i]).c_str());
                }
                ImGui::EndTable();
            }
            ImGui::Separator();
            ImGui::TextUnformatted("Esc pause   F3 reset   F5 save   F6 slot   F7 load   F11 fullscreen");
        }
        ImGui::End();
    }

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

    if (showImGuiDemo_)
        ImGui::ShowDemoWindow(&showImGuiDemo_);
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
// File dialog
// =====================================================================================

void App::showOpenDialog()
{
    SDL_ShowOpenFileDialog(&App::onDialogResult, this, window_, dialogFilters_.data(),
                           static_cast<int>(dialogFilters_.size()), nullptr, false);
}

void SDLCALL App::onDialogResult(void* userdata, const char* const* files, int)
{
    if (!files) {
        SDL_Log("file dialog failed: %s", SDL_GetError());
        return;
    }
    if (!files[0])
        return; // cancelled
    auto* app = static_cast<App*>(userdata);
    std::lock_guard lock(app->dialogMutex_);
    app->dialogResult_ = files[0];
}

} // namespace frontend
