// emu-headless: runs a system without a window and prints hashes of its output.
// Used for regression tests against test ROMs and for quick experiments.
//
//   emu-headless [options] [rom]
//     --system <id>        force a system instead of auto-detecting it from the ROM
//     --frames <n>         frames to run (default 60)
//     --hold <button>[@from[-to]]  keep a button pressed for the whole run, or from frame
//                          `from` (0-based) up to and including `to` (repeatable)
//     --option <id>=<n>    set a system option to choice n (repeatable)
//     --seed <n>           entropy seed (default 0, for reproducible runs)
//     --ppm <file>         write the final frame as a PPM image
//     --png <file>         write the final frame as a PNG image
//     --dump-views <prefix> write each debugger view (tiles, maps, ...) as <prefix><view>.png
//     --list               list the available systems and their options

#include "emu/SystemRegistry.h"
#include "emu/Util.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int usage()
{
    std::fprintf(stderr,
                 "usage: emu-headless [--system id] [--frames n] [--hold button[@from[-to]]]... [--option id=n]...\n"
                 "                    [--seed n] [--ppm file] [--png file]\n"
                 "                    [--dump-views prefix] [rom]\n"
                 "       emu-headless --list\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    emu::SystemRegistry registry;
    emu::registerAllSystems(registry);

    std::string systemId, romPath, ppmPath, pngPath, viewPrefix;
    std::vector<std::string> held;
    std::vector<std::pair<std::string, int>> optionValues;
    std::uint64_t seed = 0;
    long frames = 60;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--list") {
            for (const auto& s : registry.all()) {
                std::printf("%-12s %s\n", s.id.c_str(), s.name.c_str());
                const auto instance = s.create(); // keep alive: info() refers into it
                for (const auto& o : instance->info().options) {
                    std::printf("    --option %s=<n>   %s:", o.id.c_str(), o.name.c_str());
                    for (std::size_t c = 0; c < o.choices.size(); ++c)
                        std::printf("  %zu=%s%s", c, o.choices[c].c_str(),
                                    static_cast<int>(c) == o.defaultChoice ? "*" : "");
                    std::printf("\n");
                }
            }
            return 0;
        } else if (arg == "--system" && hasValue) {
            systemId = argv[++i];
        } else if (arg == "--frames" && hasValue) {
            frames = std::strtol(argv[++i], nullptr, 10);
        } else if (arg == "--hold" && hasValue) {
            held.emplace_back(argv[++i]);
        } else if (arg == "--option" && hasValue) {
            const std::string value = argv[++i];
            const auto eq = value.find('=');
            if (eq == std::string::npos)
                return usage();
            optionValues.emplace_back(value.substr(0, eq), std::atoi(value.c_str() + eq + 1));
        } else if (arg == "--seed" && hasValue) {
            seed = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--ppm" && hasValue) {
            ppmPath = argv[++i];
        } else if (arg == "--png" && hasValue) {
            pngPath = argv[++i];
        } else if (arg == "--dump-views" && hasValue) {
            viewPrefix = argv[++i];
        } else if (!arg.empty() && arg[0] != '-' && romPath.empty()) {
            romPath = arg;
        } else {
            return usage();
        }
    }

    std::vector<std::uint8_t> rom;
    if (!romPath.empty()) {
        auto data = emu::readFile(emu::pathFromUtf8(romPath));
        if (!data) {
            std::fprintf(stderr, "error: cannot read '%s'\n", romPath.c_str());
            return 1;
        }
        rom = std::move(*data);
    }

    const emu::SystemDescriptor* descriptor = nullptr;
    if (!systemId.empty())
        descriptor = registry.find(systemId);
    else if (!romPath.empty())
        descriptor = registry.detect(rom, emu::lowerExtension(emu::pathFromUtf8(romPath)));
    if (!descriptor) {
        std::fprintf(stderr, "error: no matching system (use --list / --system)\n");
        return 1;
    }
    if (rom.empty() && !descriptor->romOptional) {
        std::fprintf(stderr, "error: system '%s' needs a ROM\n", descriptor->id.c_str());
        return 1;
    }

    auto system = descriptor->create();
    for (const auto& [id, choice] : optionValues) {
        system->setOption(id, choice);
        if (system->getOption(id) != choice) {
            std::fprintf(stderr, "error: invalid option %s=%d (see --list)\n", id.c_str(), choice);
            return 1;
        }
    }

    emu::LoadOptions options;
    options.romName = emu::pathToUtf8(emu::pathFromUtf8(romPath).filename());
    options.entropySeed = seed;
    if (auto result = system->loadRom(rom, options); !result) {
        std::fprintf(stderr, "error: %s\n", result.error.c_str());
        return 1;
    }

    struct Hold {
        std::size_t button;
        long from, to;
    };
    std::vector<Hold> holds;
    const auto& layout = system->info().input;
    for (const auto& spec : held) {
        const auto at = spec.find('@');
        const std::string name = spec.substr(0, at);
        Hold h{0, 0, frames};
        if (at != std::string::npos) {
            char* end = nullptr;
            h.from = std::strtol(spec.c_str() + at + 1, &end, 10);
            h.to = *end == '-' ? std::strtol(end + 1, nullptr, 10) : frames;
        }
        bool found = false;
        for (std::size_t b = 0; b < layout.buttons.size(); ++b) {
            if (layout.buttons[b].name == name) {
                h.button = b;
                holds.push_back(h);
                found = true;
            }
        }
        if (!found) {
            std::fprintf(stderr, "error: system '%s' has no button '%s'\n", descriptor->id.c_str(), name.c_str());
            return 1;
        }
    }

    std::uint64_t audioHash = emu::fnv1a64({});
    std::vector<std::int16_t> audio(1 << 16);
    std::size_t audioSamples = 0;
    for (long f = 0; f < frames; ++f) {
        emu::InputState input;
        for (const auto& h : holds)
            if (f >= h.from && f <= h.to)
                input.set(h.button, true);
        system->setInput(0, input);
        system->runFrame();
        while (const std::size_t n = system->readAudio(audio)) {
            audioHash = emu::fnv1a64({reinterpret_cast<const std::uint8_t*>(audio.data()), n * sizeof(std::int16_t)},
                                     audioHash);
            audioSamples += n;
        }
    }

    const emu::FrameView frame = system->frame();
    std::printf("system:  %s\n", descriptor->id.c_str());
    std::printf("frames:  %ld\n", frames);
    std::printf("video:   %dx%d  hash %016llx\n", frame.width, frame.height,
                static_cast<unsigned long long>(emu::hashFrame(frame)));
    std::printf("audio:   %zu samples  hash %016llx\n", audioSamples, static_cast<unsigned long long>(audioHash));

    if (!ppmPath.empty() && !emu::writePpm(emu::pathFromUtf8(ppmPath), frame)) {
        std::fprintf(stderr, "error: cannot write '%s'\n", ppmPath.c_str());
        return 1;
    }
    if (!pngPath.empty() && !emu::writePng(emu::pathFromUtf8(pngPath), frame)) {
        std::fprintf(stderr, "error: cannot write '%s'\n", pngPath.c_str());
        return 1;
    }
    if (!viewPrefix.empty()) {
        emu::IDebugger* dbg = system->debugger();
        if (!dbg) {
            std::fprintf(stderr, "error: system '%s' has no debugger views\n", descriptor->id.c_str());
            return 1;
        }
        for (int v = 0; v < static_cast<int>(dbg->views().size()); ++v) {
            std::string name = dbg->views()[static_cast<std::size_t>(v)].name;
            for (char& c : name)
                c = c == ' ' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            emu::FrameBuffer image;
            dbg->renderView(v, {}, image);
            const std::string file = viewPrefix + name + ".png";
            if (!emu::writePng(emu::pathFromUtf8(file), image.view())) {
                std::fprintf(stderr, "error: cannot write '%s'\n", file.c_str());
                return 1;
            }
            std::printf("view:    %s\n", file.c_str());
        }
    }
    return 0;
}
