#include "emu/SystemRegistry.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace emu {

namespace {

std::string toLower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

void SystemRegistry::add(SystemDescriptor descriptor)
{
    if (descriptor.id.empty() || !descriptor.create)
        throw std::invalid_argument("SystemRegistry: a system needs an id and a factory");
    if (find(descriptor.id))
        throw std::invalid_argument("SystemRegistry: duplicate system id '" + descriptor.id + "'");
    for (auto& ext : descriptor.extensions)
        ext = toLower(ext);
    systems_.push_back(std::move(descriptor));
}

const SystemDescriptor* SystemRegistry::find(std::string_view id) const
{
    auto it = std::find_if(systems_.begin(), systems_.end(), [&](const auto& s) { return s.id == id; });
    return it == systems_.end() ? nullptr : &*it;
}

ProbeScore SystemRegistry::score(const SystemDescriptor& system, std::span<const std::uint8_t> rom,
                                 std::string_view extension) const
{
    const std::string ext = toLower(extension);
    if (system.probe)
        return system.probe(rom, ext);
    const bool match = std::find(system.extensions.begin(), system.extensions.end(), ext) != system.extensions.end();
    return match ? ProbeScore::Extension : ProbeScore::No;
}

const SystemDescriptor* SystemRegistry::detect(std::span<const std::uint8_t> rom, std::string_view extension) const
{
    const SystemDescriptor* best = nullptr;
    ProbeScore bestScore = ProbeScore::No;
    for (const auto& system : systems_) {
        const ProbeScore s = score(system, rom, extension);
        if (s > bestScore) {
            best = &system;
            bestScore = s;
        }
    }
    return best;
}

} // namespace emu
