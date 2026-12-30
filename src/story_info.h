// The Story chapter and objective, for the RIG, the start menu and the companion window. Reading never changes the game.
#pragma once

#include <string>

#include "memory.h"

namespace story {

struct Chapter {
    std::string number, title;  // "Chapter 5", "Leaving Traces"; empty outside the Story's levels
};
Chapter chapter();

// Main thread. UTF-8, in the game's language; empty without an objective.
std::string objective(u32 world);

}  // namespace story
