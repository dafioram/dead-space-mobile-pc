// Finds sound files that the game's own EAAudioCore can decode and sps_decode.h cannot. Edited games may have them.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include "sps_decode.h"

namespace sps_scan {

// EA::Audio::Core::SndPlayerDecoderIndexToGuid; the index is the low half of the codec byte. nullptr if the game has no
// decoder for it either (EA-XMA, 3, is in that table without one), so that changing players would not help.
inline const char* original_player_codec(std::uint8_t codec) {
    switch (codec) {
    case 0x12: return "16-bit PCM";
    case 0x14: return "EA-XAS1";
    case 0x15: return "EALayer3 v1";
    case 0x16: return "EALayer3 v2 PCM";
    case 0x17: return "EALayer3 v2 spike";
    case 0x19: return "EA Speex";
    default: return nullptr;
    }
}

inline bool is_sps(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == ".sps";
}

// Names and sizes of the .sps files under `dir`, in one number that does not depend on their order. Every known edition
// of the game has the same ones, so opening all 686 (seconds, on a cold disk) is only worth it if this differs.
constexpr std::uint64_t kStockFiles = 0xd2abb9f68acc8d57ull;
inline std::uint64_t names_and_sizes(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    std::uint64_t sum = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!is_sps(it->path())) continue;
        std::error_code size_ec;
        const std::uint64_t size = it->file_size(size_ec);
        std::uint64_t h = 0xcbf29ce484222325ull;  // FNV-1a
        const auto add = [&h](unsigned char c) { h = (h ^ c) * 0x100000001b3ull; };
        for (const char8_t c : it->path().lexically_relative(dir).generic_u8string()) add(static_cast<unsigned char>(c));
        for (int shift = 0; shift < 64; shift += 8) add(static_cast<unsigned char>(size >> shift));
        sum += h;
    }
    return sum;
}

struct Unsupported {
    std::filesystem::path file;
    std::uint8_t codec = 0;
};

// The first .sps under `dir` that needs the original player. Damaged files do not count: neither player reads them.
inline std::optional<Unsupported> find_unsupported(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!is_sps(it->path())) continue;
        std::array<char, 256> head{};
        std::ifstream f(it->path(), std::ios::binary);
        f.read(head.data(), std::streamsize(head.size()));
        sps_decode::Header hdr;
        if (sps_decode::parse_header(reinterpret_cast<const std::uint8_t*>(head.data()), std::size_t(f.gcount()), hdr) &&
            !sps_decode::can_decode(hdr.codec) && original_player_codec(hdr.codec)) {
            return Unsupported{it->path(), hdr.codec};
        }
    }
    return std::nullopt;
}

}  // namespace sps_scan
