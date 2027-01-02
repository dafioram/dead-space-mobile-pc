// The end of a message about game files or saves that could not be used at startup: what the player can do about it.
#pragma once
#include <string>

namespace startup_problem {
// Whether a file can be made in this folder, or in the closest folder above it that exists. Tries it; leaves nothing behind.
bool can_write(const std::string& folder);
// "\n\n..." for a folder the game may not write to, or "" if it may.
std::string folder_advice(const std::string& folder);
// Names the log, but not when that could not be written either.
std::string see_log(bool log_is_open);
}  // namespace startup_problem
