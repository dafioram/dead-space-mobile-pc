// Runs the game's software skinning natively. It is the largest single cost of a fight: every vertex of every character is
// moved on the CPU in each frame. See skinning.h for the arithmetic.
#pragma once

#include "memory.h"

namespace native_skinning {

// --no-native-skinning: this run only
void set_enabled(bool on);

// Called after library loading and before any guest execution. Any other library is left unchanged.
bool install();

// The two functions of the game, with their arguments as they get them (r0-r3, then the stack). Null when done, otherwise why
// this call has to be left to the game's own code; the vertices it is about are then in no particular state.
inline constexpr int kPositionArguments = 16, kNormalArguments = 15;
const char* skin_positions(const u32* arguments);
const char* skin_normals(const u32* arguments);

}  // namespace native_skinning
