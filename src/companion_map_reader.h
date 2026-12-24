// Copies what the companion's map shows out of the running game. Reading never changes the game.
#pragma once

#include <string>

#include "companion_state.h"
#include "memory.h"

namespace companion {

// Main thread, between game frames. `level` tells levels apart.
MapState read_map(u32 player, u32 world, const std::string& level);

}  // namespace companion
