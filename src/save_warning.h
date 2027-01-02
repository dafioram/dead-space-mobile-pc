// What the player is told on the screen when a save file or the settings could not be written. The game itself says
// nothing then. save_io reports here; any thread may.
#pragma once
#include <optional>
#include <string>

namespace save_warning {
// This file could not be written; its old contents are still there. `error` is an errno value.
void failed(const std::string& file, bool settings, int error);
// This file is written now, so an earlier warning about it is out of date.
void written(const std::string& file);

struct Text {
    const char* title;
    std::string reason;
};
// Once per frame that is shown, with the time since the last one. A warning stays for some seconds of frames, so it is not
// missed when saving fails during a loading screen.
std::optional<Text> frame(double seconds);
}  // namespace save_warning
