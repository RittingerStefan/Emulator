#include "emu/StateFile.h"

#include <array>

namespace emu {

namespace {

constexpr std::array<char, 8> kMagic{'E', 'M', 'U', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kFormatVersion = 1;

void writeHeader(StateWriter& w, const SystemInfo& info)
{
    w.io(kMagic);
    w.io(kFormatVersion);
    w.io(info.id);
    w.io(info.stateVersion);
}

void checkHeader(StateReader& r, const SystemInfo& info)
{
    std::array<char, 8> magic{};
    r.io(magic);
    if (magic != kMagic)
        throw StateError("not a save state file");

    if (r.read<std::uint32_t>() != kFormatVersion)
        throw StateError("unsupported save state format version");

    std::string id;
    r.io(id);
    if (id != info.id)
        throw StateError("save state belongs to system '" + id + "', not '" + info.id + "'");

    if (r.read<std::uint32_t>() != info.stateVersion)
        throw StateError("save state was made by an incompatible version of the '" + info.id + "' core");
}

} // namespace

std::vector<std::uint8_t> saveSystemState(const ISystem& system)
{
    StateWriter w;
    writeHeader(w, system.info());
    system.saveState(w);
    return w.take();
}

void loadSystemState(ISystem& system, std::span<const std::uint8_t> data)
{
    StateReader r(data);
    checkHeader(r, system.info()); // nothing has been modified yet if this throws

    // A payload error can leave the system half-loaded, so keep a backup to roll back to.
    StateWriter backup;
    system.saveState(backup);
    try {
        system.loadState(r);
        if (!r.atEnd())
            throw StateError("save state has trailing data");
    } catch (...) {
        StateReader restore(backup.data());
        system.loadState(restore);
        throw;
    }
}

} // namespace emu
