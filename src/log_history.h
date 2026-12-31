// The log of the run before: a new run would erase it, and with it the reason for a crash if the player simply starts the
// game again. No game needed, for unit tests.
#pragma once
#include "host_file.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <system_error>

namespace log_history {

inline constexpr const char* kNormalEnd = "run ended normally";  // the last line of a run that was not cut off

enum class Last { none, normal, unexpected };

// "x/deadspace.log" -> "x/deadspace.previous.log"
inline std::string previous_name(const std::string& log) {
    const size_t slash = log.find_last_of("/\\"), dot = log.rfind('.');
    const bool extension = dot != std::string::npos && (slash == std::string::npos || dot > slash + 1);
    return extension ? log.substr(0, dot) + ".previous" + log.substr(dot) : log + ".previous";
}

// How a run ended, from the last part of its log. Before kNormalEnd was written, a normal end only had "shutting down".
inline Last how_it_ended(const std::string& tail) {
    if (tail.empty()) return Last::none;
    if (tail.find(" E CRASH: ") != std::string::npos) return Last::unexpected;
    return tail.find(kNormalEnd) != std::string::npos || tail.find(" I shutting down") != std::string::npos ? Last::normal : Last::unexpected;
}

// Before the log is opened: moves the one of the last run out of the way. Last::none if there was none, or if it could not
// be moved, as while another copy of the game writes to it.
inline Last keep(const std::string& log) {
    std::string tail;
    {
        std::ifstream f(host_file::path(log), std::ios::binary | std::ios::ate);
        if (!f.is_open()) return Last::none;
        const std::streamoff size = f.tellg(), part = std::min<std::streamoff>(size, 65536);
        f.seekg(size - part);
        tail.resize(size_t(part));
        f.read(tail.data(), part);
        tail.resize(size_t(std::max<std::streamsize>(f.gcount(), 0)));
    }
    if (tail.empty()) return Last::none;
    std::error_code ec;
    std::filesystem::rename(host_file::path(log), host_file::path(previous_name(log)), ec);
    return ec ? Last::none : how_it_ended(tail);
}

}  // namespace log_history
