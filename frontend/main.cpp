// Desktop frontend entry point.
//
//   emulator [rom] [--system <id>]
//
// With only --system, systems that can run without a ROM (e.g. "testcard") start directly.

#include "App.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <string>

int main(int argc, char** argv)
{
    frontend::LaunchOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--system" && i + 1 < argc)
            options.systemId = argv[++i];
        else if (!arg.starts_with("--") && options.romPath.empty())
            options.romPath = arg;
        else
            SDL_Log("ignoring argument '%s'", arg.c_str());
    }

    SDL_SetAppMetadata("Emulator", "0.1.0", nullptr);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Emulator", SDL_GetError(), nullptr);
        return 1;
    }

    const float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    SDL_Window* window = SDL_CreateWindow("Emulator", static_cast<int>(800 * scale), static_cast<int>(720 * scale),
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Emulator", SDL_GetError(), nullptr);
        SDL_Quit();
        return 1;
    }

    int result = 0;
    {
        frontend::App app(window, renderer);
        result = app.run(options);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
