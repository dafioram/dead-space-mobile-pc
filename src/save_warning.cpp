#include "save_warning.h"

#include <algorithm>
#include <cerrno>
#include <map>
#include <mutex>

namespace save_warning {
namespace {

constexpr double kShown = 10.0;     // seconds
constexpr double kLongFrame = 0.1;  // a longer one was a pause in drawing: nobody could read then

struct Problem {
    bool settings = false;
    int error = 0;
    double left = 0;
};
std::mutex g_lock;
std::map<std::string, Problem> g_problems;

std::string reason_of(int error) {
    switch (error) {
    case EACCES:
    case EPERM:
    case EROFS: return "The game is not allowed to write to its save folder.";
    case ENOSPC: return "The disk is full.";
    case EBUSY: return "Another program is using the file.";
    default: return "The file could not be written (error " + std::to_string(error) + ").";
    }
}

}  // namespace

void failed(const std::string& file, bool settings, int error) {
    std::lock_guard lock(g_lock);
    g_problems[file] = {settings, error, kShown};
}

void written(const std::string& file) {
    std::lock_guard lock(g_lock);
    g_problems.erase(file);
}

std::optional<Text> frame(double seconds) {
    std::lock_guard lock(g_lock);
    const Problem* shown = nullptr;
    for (const auto& [file, problem] : g_problems)  // lost progress is worse than lost settings
        if (!shown || (shown->settings && !problem.settings)) shown = &problem;
    std::optional<Text> text;
    if (shown) text = Text{shown->settings ? "YOUR SETTINGS WERE NOT SAVED" : "YOUR PROGRESS WAS NOT SAVED", reason_of(shown->error)};
    const double passed = std::clamp(seconds, 0.0, kLongFrame);
    for (auto& [file, problem] : g_problems) problem.left -= passed;
    std::erase_if(g_problems, [](const auto& item) { return item.second.left <= 0; });
    return text;
}

}  // namespace save_warning
