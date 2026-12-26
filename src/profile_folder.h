// Chooses the userdata root (saves and port_settings.ini) at start.
//
// RecompLauncher gives every game one data folder in RECOMPLAUNCHER_DATA. Its Easy Setup starts the game with
// "--data {data}/userdata" (recomplauncher.json); with Easy Setup skipped there are no arguments, only the variable.
// Both lead to the launcher's folder. Before v1.4.1 the variable was not read, so players who skipped Easy Setup have
// their saves in userdata/ beside the executable. While that folder has a game, it is kept: without Easy Setup always, with
// it for as long as the launcher's folder has never had a game. So an update never hides the saves in use.
#pragma once
#include <string>

namespace profile_folder {

enum class Reason {
    given,        // --data
    beside_game,  // the default
    launcher,     // the launcher's folder
    kept_old,     // under the launcher, but the saves are still beside the executable
};

struct Choice {
    std::string path;
    Reason reason;
};

// All paths are UTF-8. `base` is the executable's folder with a trailing separator, `data` is --data or empty,
// `launcher_data` is RECOMPLAUNCHER_DATA or empty. Only reads.
Choice choose(const std::string& base, const std::string& data, const std::string& launcher_data);

// RECOMPLAUNCHER_DATA as UTF-8; empty if it is not set or not an absolute path.
std::string launcher_data();

}  // namespace profile_folder
