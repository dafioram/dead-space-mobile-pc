#pragma once
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// Host-only I/O, not guest stdio or transactional profile I/O. Path strings at
// the port boundary are UTF-8; do not pass them to the Windows ANSI CRT APIs.
namespace host_file {
inline std::filesystem::path path(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}
inline std::string utf8(const std::filesystem::path& native) {
    auto text = native.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}
inline std::FILE* open(const std::string& name, const char* mode) {
#ifdef _WIN32
    return _wfopen(path(name).c_str(), path(mode).c_str());
#else
    return std::fopen(name.c_str(), mode);
#endif
}
inline std::FILE* reopen(const std::string& name, const char* mode, std::FILE* stream) {
#ifdef _WIN32
    return _wfreopen(path(name).c_str(), path(mode).c_str(), stream);
#else
    return std::freopen(name.c_str(), mode, stream);
#endif
}
// The rest of an open file. False on a read error, for which istreambuf_iterator throws with libstdc++.
inline bool read_rest(std::istream& in, std::vector<std::uint8_t>& out) {
    char block[16384];
    while (in.read(block, sizeof block) || in.gcount() > 0) out.insert(out.end(), block, block + in.gcount());
    return !in.bad();
}
// Reads and deletes a one-shot message file. Returns false, leaving the file for a later try, when it is
// missing or another process briefly blocks reading or deleting it, so each message is taken exactly once.
inline bool take_text(const std::string& name, std::string& out) {
    std::ifstream f(path(name), std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream text;
    if (f.peek() != std::ifstream::traits_type::eof()) text << f.rdbuf();
    if (f.bad() || text.fail()) return false;
    f.close();
    std::error_code ec;
    if (!std::filesystem::remove(path(name), ec) || ec) return false;
    out = text.str();
    return true;
}
}  // namespace host_file
