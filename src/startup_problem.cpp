#include "startup_problem.h"

#include <chrono>
#include <cstdio>
#include <filesystem>

#include "host_file.h"

namespace startup_problem {
namespace {

namespace fs = std::filesystem;

fs::path existing(const std::string& folder) {
    std::error_code ec;
    fs::path p = fs::absolute(host_file::path(folder), ec).lexically_normal();
    while (!fs::is_directory(p, ec) && p.has_parent_path() && p != p.parent_path()) p = p.parent_path();
    return p;
}

}  // namespace

bool can_write(const std::string& folder) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path probe = existing(folder) / (".ds-write-test-" + std::to_string(stamp) + ".tmp");
    std::error_code ec;
    if (fs::exists(probe, ec)) return true;  // never an existing file (mode "x" is unknown to the older C library of Windows)
    std::FILE* file = host_file::open(host_file::utf8(probe), "wb");
    if (!file) return false;
    std::fclose(file);
    fs::remove(probe, ec);
    return true;
}

std::string folder_advice(const std::string& folder) {
    if (can_write(folder)) return "";
    return "\n\nThe game is not allowed to write to this folder:\n" + host_file::utf8(existing(folder)) +
           "\n\nMove the whole game folder to another place, for example into Documents"
#ifdef _WIN32
           " (not Program Files)"
#endif
           ", and start it again.";
}

std::string see_log(bool log_is_open) { return log_is_open ? "\nSee deadspace.log." : ""; }

}  // namespace startup_problem
