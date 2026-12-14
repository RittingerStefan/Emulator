#pragma once

#include "emu/ISystem.h"

#include <cstdint>
#include <span>
#include <vector>

namespace emu {

// A complete save state: header (magic, format version, system id, system state version)
// followed by the system's payload.
std::vector<std::uint8_t> saveSystemState(const ISystem& system);

// Throws StateError if the data is malformed or belongs to another system / version.
// On failure the system is restored to the state it had before the call.
void loadSystemState(ISystem& system, std::span<const std::uint8_t> data);

} // namespace emu
