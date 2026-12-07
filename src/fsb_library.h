// Lightweight multi-bank FSB4 index and on-demand clip loader for native host audio.
// Indexes only each bank's 48-byte header + sample table (a few KB per bank) and seeks directly
// to the requested PCM16 clip payload on demand, avoiding loading multi-hundred-MB banks into RAM.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio_mixer.h"
#include "fsb4.h"

namespace fsb_library {

struct Entry {
    std::size_t bank_index = 0;
    std::uint32_t sample_index = 0;
    std::string bank_name;  // lowercase filename, e.g. "weapons.fsb"
    fsb4::Sample sample;
};

namespace detail {

inline std::string ascii_lower(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline std::string stem_lower(const std::string& path_or_name) {
    std::string s = path_or_name;
    const std::size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s.erase(0, slash + 1);
    const std::size_t dot = s.rfind('.');
    if (dot != std::string::npos) s.erase(dot);
    return ascii_lower(std::move(s));
}

inline bool parse_uint(const std::string& s, std::uint32_t& out) {
    if (s.empty()) return false;
    std::uint64_t v = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9') return false;
        v = v * 10u + std::uint64_t(ch - '0');
        if (v > 0xFFFFFFFFull) return false;
    }
    out = std::uint32_t(v);
    return true;
}

}  // namespace detail

class Library {
public:
    void clear() {
        banks_.clear();
        entries_.clear();
        by_bank_and_name_.clear();
        by_bank_and_index_.clear();
        by_stem_.clear();
    }

    bool empty() const { return entries_.empty(); }
    std::size_t bank_count() const { return banks_.size(); }
    std::size_t clip_count() const { return entries_.size(); }

    // Indexes a single FSB4 file by reading only its header + sample table.
    bool index_file(const std::filesystem::path& file_path, std::string* err = nullptr) {
        std::error_code ec;
        const auto file_size = std::filesystem::file_size(file_path, ec);
        if (ec || file_size < fsb4::kHeaderSize) {
            if (err) *err = "unable to stat or read FSB4 header";
            return false;
        }
        std::ifstream f(file_path, std::ios::binary);
        if (!f) {
            if (err) *err = "failed to open FSB4 file";
            return false;
        }
        std::uint8_t hdr_bytes[fsb4::kHeaderSize];
        if (!f.read(reinterpret_cast<char*>(hdr_bytes), fsb4::kHeaderSize)) {
            if (err) *err = "short read on FSB4 header";
            return false;
        }
        fsb4::BankHeader hdr;
        if (!fsb4::parse_header(hdr_bytes, fsb4::kHeaderSize, hdr, err)) return false;
        if (hdr.shdr_size > file_size - fsb4::kHeaderSize) {
            if (err) *err = "FSB4 sample table exceeds file size";
            return false;
        }
        const std::size_t table_bytes = fsb4::kHeaderSize + std::size_t(hdr.shdr_size);
        std::vector<std::uint8_t> table(table_bytes);
        std::memcpy(table.data(), hdr_bytes, fsb4::kHeaderSize);
        if (hdr.shdr_size > 0 &&
            !f.read(reinterpret_cast<char*>(table.data() + fsb4::kHeaderSize), std::streamsize(hdr.shdr_size))) {
            if (err) *err = "short read on FSB4 sample table";
            return false;
        }

        std::vector<fsb4::Sample> samples;
        if (!fsb4::parse_sample_table(table.data(), table.size(), std::size_t(file_size), samples, err)) {
            return false;
        }

        const std::size_t bank_idx = banks_.size();
        const std::string bank_name = detail::ascii_lower(file_path.filename().string());
        banks_.push_back(file_path);

        for (std::uint32_t i = 0; i < samples.size(); ++i) {
            const std::size_t entry_idx = entries_.size();
            Entry e;
            e.bank_index = bank_idx;
            e.sample_index = i;
            e.bank_name = bank_name;
            e.sample = std::move(samples[i]);
            const std::string stem = detail::stem_lower(e.sample.name);
            const std::string full_name = detail::ascii_lower(e.sample.name);
            by_bank_and_index_[bank_name + "#" + std::to_string(i)] = entry_idx;
            by_bank_and_name_.emplace(bank_name + "#" + full_name, entry_idx);
            if (!stem.empty()) {
                by_bank_and_name_.emplace(bank_name + "#" + stem, entry_idx);
                by_stem_.emplace(stem, entry_idx);
            }
            entries_.push_back(std::move(e));
        }
        return true;
    }

    // Scans a directory (non-recursive) for *.fsb banks in sorted filename order.
    std::size_t index_directory(const std::filesystem::path& dir) {
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) return 0;
        std::vector<std::filesystem::path> paths;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            const std::string ext = detail::ascii_lower(de.path().extension().string());
            if (ext == ".fsb") paths.push_back(de.path());
        }
        std::sort(paths.begin(), paths.end());
        std::size_t loaded_banks = 0;
        for (const auto& p : paths) {
            if (index_file(p)) ++loaded_banks;
        }
        return loaded_banks;
    }

    // True when `ref` explicitly requests an FSB4 clip (`fsb://bank.fsb#clip` or `bank.fsb#clip`).
    static bool is_explicit_ref(const std::string& ref) {
        if (ref.rfind("fsb://", 0) == 0) return true;
        const std::size_t hash = ref.find('#');
        if (hash == std::string::npos || hash < 4) return false;
        return detail::ascii_lower(ref.substr(hash - 4, 4)) == ".fsb";
    }

    // Resolves either an explicit bank reference (`fsb://weapons.fsb#fire_loop`, `weapons.fsb#2`)
    // or a bare path/stem fallback (`published/sounds/sfx/foo.sps` -> stem `foo`).
    const Entry* find(const std::string& ref) const {
        if (entries_.empty() || ref.empty()) return nullptr;
        std::string s = ref;
        if (s.rfind("fsb://", 0) == 0) s.erase(0, 6);
        const std::size_t hash = s.find('#');
        if (hash != std::string::npos) {
            std::string bank = s.substr(0, hash);
            const std::size_t slash = bank.find_last_of("/\\");
            if (slash != std::string::npos) bank.erase(0, slash + 1);
            bank = detail::ascii_lower(std::move(bank));
            const std::string target = s.substr(hash + 1);
            std::uint32_t idx = 0;
            if (detail::parse_uint(target, idx)) {
                auto it = by_bank_and_index_.find(bank + "#" + std::to_string(idx));
                if (it != by_bank_and_index_.end()) return &entries_[it->second];
            }
            auto it = by_bank_and_name_.find(bank + "#" + detail::ascii_lower(target));
            if (it != by_bank_and_name_.end()) return &entries_[it->second];
            it = by_bank_and_name_.find(bank + "#" + detail::stem_lower(target));
            if (it != by_bank_and_name_.end()) return &entries_[it->second];
            return nullptr;
        }
        const std::string stem = detail::stem_lower(s);
        auto it = by_stem_.find(stem);
        return it != by_stem_.end() ? &entries_[it->second] : nullptr;
    }

    // Seeks directly to the indexed clip's payload and decodes PCM16 to an audio_mixer::Clip.
    bool load_clip(const Entry& e, audio_mixer::Clip& out, bool loop_override = false,
                   std::string* err = nullptr) const {
        auto fail = [&](const char* msg) {
            if (err) *err = msg;
            return false;
        };
        if (e.bank_index >= banks_.size()) return fail("invalid FSB4 bank index");
        if ((e.sample.mode & fsb4::kModePcm16) == 0) return fail("FSB4 sample is not uncompressed PCM16");
        if (e.sample.channels == 0 || e.sample.channels > 8 || e.sample.sample_rate == 0) {
            return fail("invalid FSB4 sample format");
        }
        const std::size_t need_bytes =
            std::size_t(e.sample.sample_count) * std::size_t(e.sample.channels) * 2u;
        if (need_bytes == 0 || e.sample.data_bytes < need_bytes) {
            return fail("FSB4 sample payload shorter than PCM16 frame count");
        }
        std::ifstream f(banks_[e.bank_index], std::ios::binary);
        if (!f) return fail("failed to open FSB4 bank file");
        f.seekg(std::streamoff(e.sample.data_offset), std::ios::beg);
        if (!f) return fail("failed to seek to FSB4 sample offset");

        std::vector<std::uint8_t> raw(need_bytes);
        if (!f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(need_bytes))) {
            return fail("short read on FSB4 sample payload");
        }

        std::vector<float> fpcm;
        if (!fsb4::pcm16_bytes_to_float(raw.data(), raw.size(), e.sample.sample_count, e.sample.channels, fpcm, err)) {
            return false;
        }
        out = {};
        out.sample_rate = e.sample.sample_rate;
        out.channels = e.sample.channels;
        out.frame_count = e.sample.sample_count;
        out.loop = loop_override || ((e.sample.mode & fsb4::kModeLoopNormal) != 0);
        out.loop_start = e.sample.loop_start < e.sample.sample_count ? e.sample.loop_start : 0;
        out.samples = std::move(fpcm);
        return true;
    }

private:
    std::vector<std::filesystem::path> banks_;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, std::size_t> by_bank_and_name_;
    std::unordered_map<std::string, std::size_t> by_bank_and_index_;
    std::unordered_map<std::string, std::size_t> by_stem_;
};

}  // namespace fsb_library
