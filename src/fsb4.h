// Lightweight FMOD Sound Bank v4 (FSB4) reader for uncompressed PCM16 clips.
// All 8 iOS Dead Space audio banks (652 clips) store raw little-endian PCM16 (mode 0x10).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace fsb4 {

constexpr std::uint32_t kModeLoopNormal = 0x00000002u;
constexpr std::uint32_t kModePcm16 = 0x00000010u;

struct BankHeader {
    std::uint32_t num_samples = 0;
    std::uint32_t shdr_size = 0;
    std::uint32_t data_size = 0;
};

struct Sample {
    std::string name;
    std::uint32_t sample_count = 0;   // frames per channel
    std::uint32_t data_offset = 0;    // byte offset inside the FSB4 buffer
    std::uint32_t data_bytes = 0;     // encoded payload bytes (includes FMOD loop-overlap padding)
    std::uint32_t loop_start = 0;
    std::uint32_t loop_end = 0;
    std::uint32_t mode = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;

    std::uint32_t duration_ms() const {
        if (sample_rate == 0) return 0;
        return std::uint32_t((std::uint64_t(sample_count) * 1000u) / sample_rate);
    }
};

constexpr std::size_t kHeaderSize = 48;
constexpr std::size_t kMinSampleHdr = 80;

namespace detail {

inline std::uint16_t rd16(const std::uint8_t* p) {
    return std::uint16_t(p[0]) | std::uint16_t(std::uint16_t(p[1]) << 8);
}

inline std::uint32_t rd32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}

inline void wr16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(std::uint8_t(v & 0xFFu));
    out.push_back(std::uint8_t((v >> 8) & 0xFFu));
}

inline void wr32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(std::uint8_t(v & 0xFFu));
    out.push_back(std::uint8_t((v >> 8) & 0xFFu));
    out.push_back(std::uint8_t((v >> 16) & 0xFFu));
    out.push_back(std::uint8_t((v >> 24) & 0xFFu));
}

}  // namespace detail

// Parses the 48-byte FSB4 bank header without requiring the full bank payload in memory.
inline bool parse_header(const std::uint8_t* data, std::size_t size, BankHeader& out,
                         std::string* err = nullptr) {
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    out = {};
    if (!data || size < kHeaderSize) return fail("buffer too small for FSB4 header");
    if (std::memcmp(data, "FSB4", 4) != 0) return fail("not an FSB4 bank");
    out.num_samples = detail::rd32(data + 4);
    out.shdr_size = detail::rd32(data + 8);
    out.data_size = detail::rd32(data + 12);
    return true;
}

// Parses the FSB4 sample table from the first `kHeaderSize + shdr_size` bytes while validating
// sample data offsets against `total_file_size` (for seek-based on-demand loading).
inline bool parse_sample_table(const std::uint8_t* header_and_table, std::size_t table_buf_size,
                               std::size_t total_file_size, std::vector<Sample>& out,
                               std::string* err = nullptr) {
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    out.clear();
    BankHeader hdr;
    if (!parse_header(header_and_table, table_buf_size, hdr, err)) return false;
    if (hdr.shdr_size > table_buf_size - kHeaderSize) return fail("FSB4 sample header table exceeds buffer");
    if (hdr.shdr_size > total_file_size - kHeaderSize) return fail("FSB4 sample header table exceeds file");
    const std::size_t data_base = kHeaderSize + std::size_t(hdr.shdr_size);
    if (hdr.data_size > total_file_size - data_base) return fail("FSB4 sample data exceeds buffer");

    out.reserve(hdr.num_samples);
    std::size_t sh_pos = kHeaderSize;
    const std::size_t sh_end = data_base;
    std::size_t cur_off = data_base;

    for (std::uint32_t i = 0; i < hdr.num_samples; i++) {
        if (sh_pos + kMinSampleHdr > sh_end) return fail("truncated FSB4 sample header");
        const std::uint16_t hdr_len = detail::rd16(header_and_table + sh_pos);
        if (hdr_len < kMinSampleHdr || sh_pos + hdr_len > sh_end) return fail("invalid FSB4 sample header length");

        const char* raw_name = reinterpret_cast<const char*>(header_and_table + sh_pos + 2);
        std::size_t nlen = 0;
        while (nlen < 30 && raw_name[nlen] != '\0') nlen++;

        Sample s;
        s.name.assign(raw_name, nlen);
        s.sample_count = detail::rd32(header_and_table + sh_pos + 32);
        s.data_bytes = detail::rd32(header_and_table + sh_pos + 36);
        s.loop_start = detail::rd32(header_and_table + sh_pos + 40);
        s.loop_end = detail::rd32(header_and_table + sh_pos + 44);
        s.mode = detail::rd32(header_and_table + sh_pos + 48);
        s.sample_rate = detail::rd32(header_and_table + sh_pos + 52);
        s.channels = detail::rd16(header_and_table + sh_pos + 62);
        if (s.data_bytes > total_file_size - cur_off) return fail("FSB4 sample payload exceeds buffer");
        s.data_offset = std::uint32_t(cur_off);

        out.push_back(std::move(s));
        cur_off += out.back().data_bytes;
        sh_pos += hdr_len;
    }
    return true;
}

// Parses an in-memory FSB4 bank header and sample table into `out`.
inline bool parse_bank(const std::uint8_t* data, std::size_t size, std::vector<Sample>& out,
                       std::string* err = nullptr) {
    return parse_sample_table(data, size, size, out, err);
}

// Converts raw interleaved little-endian signed 16-bit PCM bytes directly to normalized float [-1, 1].
inline bool pcm16_bytes_to_float(const std::uint8_t* raw, std::size_t raw_bytes, std::uint32_t sample_count,
                                 std::uint16_t channels, std::vector<float>& out, std::string* err = nullptr) {
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    if (!raw || channels == 0 || channels > 8) return fail("invalid FSB4 PCM16 input");
    const std::size_t total_samples = std::size_t(sample_count) * std::size_t(channels);
    const std::size_t need_bytes = total_samples * 2;
    if (raw_bytes < need_bytes) return fail("truncated FSB4 PCM16 payload");
    out.resize(total_samples);
    constexpr float kInv32768 = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < total_samples; i++) {
        const auto s = static_cast<std::int16_t>(detail::rd16(raw + i * 2));
        out[i] = float(s) * kInv32768;
    }
    return true;
}

// Extracts interleaved signed 16-bit PCM frames for one PCM16 FSB4 sample, stripping trailing loop padding.
inline bool extract_pcm16(const std::uint8_t* data, std::size_t size, const Sample& s,
                          std::vector<std::int16_t>& pcm_out, std::string* err = nullptr) {
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    if (!data || (s.mode & kModePcm16) == 0) return fail("sample is not uncompressed PCM16");
    if (s.channels == 0 || s.channels > 8) return fail("invalid FSB4 channel count");
    const std::size_t total_samples = std::size_t(s.sample_count) * std::size_t(s.channels);
    const std::size_t need_bytes = total_samples * 2;
    if (s.data_bytes < need_bytes) return fail("FSB4 sample payload shorter than PCM16 frame count");
    if (std::size_t(s.data_offset) > size || need_bytes > size - std::size_t(s.data_offset))
        return fail("FSB4 sample range out of bounds");

    pcm_out.resize(total_samples);
    const std::uint8_t* src = data + s.data_offset;
    for (std::size_t i = 0; i < total_samples; i++) {
        pcm_out[i] = static_cast<std::int16_t>(detail::rd16(src + i * 2));
    }
    return true;
}

// Wraps interleaved signed 16-bit PCM frames in a standard RIFF/WAVE header.
inline std::vector<std::uint8_t> make_wav(const std::int16_t* pcm, std::size_t frame_count,
                                          std::uint32_t sample_rate, std::uint16_t channels) {
    if (!pcm || channels == 0 || sample_rate == 0) return {};
    const std::uint32_t byte_len = std::uint32_t(frame_count * channels * 2);
    std::vector<std::uint8_t> wav;
    wav.reserve(44 + byte_len);
    auto put4 = [&](const char tag[4]) { wav.insert(wav.end(), tag, tag + 4); };
    put4("RIFF");
    detail::wr32(wav, 36u + byte_len);
    put4("WAVE");
    put4("fmt ");
    detail::wr32(wav, 16u);
    detail::wr16(wav, 1u);  // PCM
    detail::wr16(wav, channels);
    detail::wr32(wav, sample_rate);
    detail::wr32(wav, sample_rate * std::uint32_t(channels) * 2u);
    detail::wr16(wav, std::uint16_t(channels * 2u));
    detail::wr16(wav, 16u);
    put4("data");
    detail::wr32(wav, byte_len);
    const std::size_t n = frame_count * channels;
    for (std::size_t i = 0; i < n; i++) detail::wr16(wav, static_cast<std::uint16_t>(pcm[i]));
    return wav;
}

}  // namespace fsb4
