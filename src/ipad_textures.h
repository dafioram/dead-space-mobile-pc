// iPad 2 HD diffuse texture & specular map indexer and on-demand decoder.
//
// Maps staged iPad 2 M3G textures (<game-dir>/ios_assets/published_ipad2/textures/)
// to runtime GL uploads via the 64-bit FNV-1a raw upload hash of the matching
// Android M3G level-0 payload (<assets>/published/textures/). Works across all
// supported Android APK variants (original ATC, legacy ETC2, Reanimated) without
// guest code hooks and without modifying UI sprite atlases (published_ipad/).
// Textures Android does not have (ipad_assets.h) are matched by the iPad's own
// smaller version (published/textures/), which is what the game then uploads.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "host_file.h"
#include "ipad_assets.h"
#include "ktx_texture.h"
#include "m3g_image.h"

namespace ipad_textures {

constexpr std::size_t kMaxM3gFileBytes = 64u * 1024u * 1024u;
constexpr std::uint32_t kMaxTextureDim = 8192u;

struct Entry {
    std::string name;          // lowercase stem (e.g. "texture_isaac_suit_01")
    std::string diffuse_path;  // non-empty if iPad 2 diffuse is a valid HD upgrade
    int diffuse_w = 0;
    int diffuse_h = 0;
    std::string spec_path;     // non-empty if iPad 2 *_spec.m3g exists
    int spec_w = 0;
    int spec_h = 0;
};

namespace detail {

inline std::string to_lower(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline bool read_file_bounded(const std::string& path, std::vector<std::uint8_t>& out) {
    out.clear();
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return false;
    std::uint8_t buf[65536];
    bool too_big = false;
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) {
        if (out.size() + n > kMaxM3gFileBytes) {
            too_big = true;
            break;
        }
        out.insert(out.end(), buf, buf + n);
    }
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (too_big || err || out.empty()) {
        out.clear();
        return false;
    }
    return true;
}

inline bool is_compressed_android_format(std::uint8_t fmt) {
    return fmt == 116 || fmt == 120 || fmt == 121;
}

inline bool is_uncompressed_rgb_format(std::uint8_t fmt) {
    return fmt == m3g_image::kFormatRgb || fmt == m3g_image::kFormatRgba;
}

inline bool is_decodable_ipad_format(std::uint8_t fmt) {
    return fmt == m3g_image::kFormatRgb || fmt == m3g_image::kFormatRgba ||
           fmt == m3g_image::kFormatPvrtc4Rgb || fmt == m3g_image::kFormatPvrtc4Rgba;
}

inline bool same_aspect_ratio(std::uint32_t w1, std::uint32_t h1, std::uint32_t w2, std::uint32_t h2) {
    if (w1 == 0 || h1 == 0 || w2 == 0 || h2 == 0) return false;
    return std::uint64_t(w1) * std::uint64_t(h2) == std::uint64_t(h1) * std::uint64_t(w2);
}

inline void downscale_rgba_half(int& w, int& h, std::vector<std::uint8_t>& rgba) {
    const int nw = std::max(1, w / 2);
    const int nh = std::max(1, h / 2);
    std::vector<std::uint8_t> dst(std::size_t(nw) * std::size_t(nh) * 4u);
    for (int y = 0; y < nh; ++y) {
        const int sy0 = std::min(y * 2, h - 1);
        const int sy1 = std::min(y * 2 + 1, h - 1);
        for (int x = 0; x < nw; ++x) {
            const int sx0 = std::min(x * 2, w - 1);
            const int sx1 = std::min(x * 2 + 1, w - 1);
            const std::uint8_t* p00 = &rgba[(std::size_t(sy0) * std::size_t(w) + std::size_t(sx0)) * 4u];
            const std::uint8_t* p10 = &rgba[(std::size_t(sy0) * std::size_t(w) + std::size_t(sx1)) * 4u];
            const std::uint8_t* p01 = &rgba[(std::size_t(sy1) * std::size_t(w) + std::size_t(sx0)) * 4u];
            const std::uint8_t* p11 = &rgba[(std::size_t(sy1) * std::size_t(w) + std::size_t(sx1)) * 4u];
            std::uint8_t* o = &dst[(std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4u];
            for (int c = 0; c < 4; ++c) {
                o[c] = std::uint8_t((int(p00[c]) + int(p10[c]) + int(p01[c]) + int(p11[c]) + 2) >> 2);
            }
        }
    }
    w = nw;
    h = nh;
    rgba.swap(dst);
}

}  // namespace detail

// Maps an M3G Image2D format byte (matching OpenGLES11Renderer::bindImage)
// to its GL upload format enum and tightly packed level-0 byte size.
inline bool android_m3g_level0_info(std::uint8_t fmt, std::uint32_t w, std::uint32_t h,
                                    std::uint32_t& gl_fmt_out, std::size_t& bytes_out) {
    if (w == 0 || h == 0 || w > kMaxTextureDim || h > kMaxTextureDim) return false;
    const std::size_t px = std::size_t(w) * std::size_t(h);
    const std::size_t blocks = std::size_t((w + 3u) / 4u) * std::size_t((h + 3u) / 4u);
    switch (fmt) {
    case 96:  gl_fmt_out = 0x1906u /*GL_ALPHA*/; bytes_out = px; return true;
    case 97:  gl_fmt_out = 0x1909u /*GL_LUMINANCE*/; bytes_out = px; return true;
    case 98:  gl_fmt_out = 0x190Au /*GL_LUMINANCE_ALPHA*/; bytes_out = px * 2u; return true;
    case 99:  gl_fmt_out = 0x1907u /*GL_RGB*/; bytes_out = px * 3u; return true;
    case 100: gl_fmt_out = 0x1908u /*GL_RGBA*/; bytes_out = px * 4u; return true;
    case 116: gl_fmt_out = tex_decode::k_ETC1_RGB8; bytes_out = blocks * 8u; return true;
    case 120: gl_fmt_out = tex_decode::k_ATC_RGB; bytes_out = blocks * 8u; return true;
    case 121: gl_fmt_out = tex_decode::k_ATC_RGBA_EXPLICIT; bytes_out = blocks * 16u; return true;
    case m3g_image::kFormatPvrtc4Rgb:
    case m3g_image::kFormatPvrtc4Rgba:
        gl_fmt_out = fmt == m3g_image::kFormatPvrtc4Rgba ? tex_decode::k_PVRTC_RGBA_4BPPV1 : tex_decode::k_PVRTC_RGB_4BPPV1;
        bytes_out = tex_decode::pvrtc4_data_size(int(w), int(h));
        return bytes_out != 0;
    default:  return false;
    }
}

// Computes the exact 64-bit FNV-1a raw upload hash that gles.cpp computes when the
// guest uploads level 0 of this Android M3G Image2D texture.
inline bool compute_m3g_upload_hash(const std::uint8_t* data, std::size_t size,
                                    std::uint64_t& hash_out, m3g_image::Image2D& img_out) {
    if (!m3g_image::parse_image2d(data, size, img_out)) return false;
    if (img_out.is_mutable) return false;
    std::uint32_t gl_fmt = 0;
    std::size_t level0_bytes = 0;
    if (!android_m3g_level0_info(img_out.format, img_out.width, img_out.height, gl_fmt, level0_bytes)) return false;
    if (img_out.pixel_bytes < level0_bytes || img_out.pixel_offset > size ||
        level0_bytes > size - img_out.pixel_offset) {
        return false;
    }
    hash_out = ktx::fnv1a_64_upload_hash(img_out.width, img_out.height, gl_fmt,
                                         data + img_out.pixel_offset, level0_bytes);
    return hash_out != 0;
}

// Returns true if an iPad 2 diffuse Image2D is a strict quality upgrade over stock Android
// (same aspect ratio, and either higher resolution or uncompressed replacing compressed).
inline bool is_diffuse_upgrade(const m3g_image::Image2D& android_img, const m3g_image::Image2D& ipad_img) {
    if (ipad_img.is_mutable || !detail::is_decodable_ipad_format(ipad_img.format)) return false;
    if (ipad_img.width == 0 || ipad_img.height == 0 ||
        ipad_img.width > kMaxTextureDim || ipad_img.height > kMaxTextureDim) {
        return false;
    }
    if (!detail::same_aspect_ratio(android_img.width, android_img.height, ipad_img.width, ipad_img.height)) {
        return false;
    }
    if (ipad_img.width > android_img.width || ipad_img.height > android_img.height) return true;
    if (ipad_img.width == android_img.width && ipad_img.height == android_img.height &&
        detail::is_uncompressed_rgb_format(ipad_img.format) &&
        detail::is_compressed_android_format(android_img.format)) {
        return true;
    }
    return false;
}

// Decodes an iPad 2 M3G diffuse texture to tightly packed RGBA8888, downscaling if needed
// to fit max_gl_dim.
inline bool decode_diffuse_rgba(const std::string& path, int max_gl_dim,
                                int& w_out, int& h_out, std::vector<std::uint8_t>& rgba_out) {
    w_out = h_out = 0;
    rgba_out.clear();
    std::vector<std::uint8_t> bytes;
    if (!detail::read_file_bounded(path, bytes)) return false;
    m3g_image::Image2D img;
    if (!m3g_image::parse_image2d(bytes.data(), bytes.size(), img)) return false;
    if (!detail::is_decodable_ipad_format(img.format) || img.width > kMaxTextureDim || img.height > kMaxTextureDim) {
        return false;
    }
    if (!m3g_image::decode_image2d_rgba(bytes.data(), bytes.size(), img, rgba_out)) return false;
    int w = int(img.width), h = int(img.height);
    const int limit = max_gl_dim > 0 ? max_gl_dim : int(kMaxTextureDim);
    while (w > limit || h > limit) {
        detail::downscale_rgba_half(w, h, rgba_out);
    }
    w_out = w;
    h_out = h;
    return !rgba_out.empty();
}

// Decodes an iPad 2 M3G specular map to tightly packed 8-bit luminance (1 byte/pixel),
// downscaling if needed to fit max_gl_dim.
inline bool decode_specular_luma(const std::string& path, int max_gl_dim,
                                 int& w_out, int& h_out, std::vector<std::uint8_t>& luma_out) {
    w_out = h_out = 0;
    luma_out.clear();
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    if (!decode_diffuse_rgba(path, max_gl_dim, w, h, rgba)) return false;
    const std::size_t n = std::size_t(w) * std::size_t(h);
    luma_out.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t* p = &rgba[i * 4u];
        luma_out[i] = std::uint8_t((77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8);
    }
    w_out = w;
    h_out = h;
    return !luma_out.empty();
}

class Index {
public:
    void clear() {
        entries_.clear();
        diffuse_count_ = 0;
        spec_count_ = 0;
    }

    // Scans <ios_assets_dir>/published_ipad2/textures/ against <android_assets_dir>/published/textures/.
    void scan(const std::string& android_assets_dir, const std::string& ios_assets_dir) {
        clear();
        if (android_assets_dir.empty() || ios_assets_dir.empty()) return;
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path and_tex_dir = host_file::path(android_assets_dir) / "published" / "textures";
        const fs::path ipad2_tex_dir = host_file::path(ios_assets_dir) / "published_ipad2" / "textures";
        if (!fs::is_directory(and_tex_dir, ec) || !fs::is_directory(ipad2_tex_dir, ec)) return;

        // Build lowercase stem -> full Android path map.
        std::unordered_map<std::string, std::string> android_stems;
        for (const auto& e : fs::directory_iterator(and_tex_dir, ec)) {
            if (!e.is_regular_file()) continue;
            if (detail::to_lower(host_file::utf8(e.path().extension())) != ".m3g") continue;
            android_stems[detail::to_lower(host_file::utf8(e.path().stem()))] = host_file::utf8(e.path());
        }
        // Those only the iPad has: the game gets its smaller version.
        for (const std::string_view name : ipad_assets::kIpadOnly) {
            const fs::path file = host_file::path(ios_assets_dir) / name;
            if (name.starts_with("published/textures/") && fs::is_regular_file(file, ec))
                android_stems.emplace(detail::to_lower(host_file::utf8(file.stem())), host_file::utf8(file));
        }
        if (android_stems.empty()) return;

        // Collect candidate iPad 2 diffuse and *_spec.m3g files matched to Android stems.
        struct Candidate {
            std::string android_path;
            std::string diffuse_path;
            std::string spec_path;
        };
        std::unordered_map<std::string, Candidate> matched;
        for (const auto& e : fs::directory_iterator(ipad2_tex_dir, ec)) {
            if (!e.is_regular_file()) continue;
            if (detail::to_lower(host_file::utf8(e.path().extension())) != ".m3g") continue;
            const std::string stem = detail::to_lower(host_file::utf8(e.path().stem()));
            const std::string full = host_file::utf8(e.path());
            constexpr std::string_view kSpecSuffix = "_spec";
            if (stem.size() > kSpecSuffix.size() &&
                stem.compare(stem.size() - kSpecSuffix.size(), kSpecSuffix.size(), kSpecSuffix) == 0) {
                const std::string base = stem.substr(0, stem.size() - kSpecSuffix.size());
                auto ait = android_stems.find(base);
                if (ait != android_stems.end()) {
                    auto& c = matched[base];
                    c.android_path = ait->second;
                    c.spec_path = full;
                }
            } else {
                auto ait = android_stems.find(stem);
                if (ait != android_stems.end()) {
                    auto& c = matched[stem];
                    c.android_path = ait->second;
                    c.diffuse_path = full;
                }
            }
        }

        // Hash each matched Android .m3g once and validate the iPad 2 diffuse / specular headers.
        std::vector<std::uint8_t> buf;
        for (const auto& [stem, cand] : matched) {
            if (!detail::read_file_bounded(cand.android_path, buf)) continue;
            std::uint64_t raw_hash = 0;
            m3g_image::Image2D and_img;
            if (!compute_m3g_upload_hash(buf.data(), buf.size(), raw_hash, and_img)) continue;

            Entry entry;
            entry.name = stem;

            if (!cand.diffuse_path.empty() && detail::read_file_bounded(cand.diffuse_path, buf)) {
                m3g_image::Image2D ip_img;
                if (m3g_image::parse_image2d(buf.data(), buf.size(), ip_img) &&
                    is_diffuse_upgrade(and_img, ip_img)) {
                    entry.diffuse_path = cand.diffuse_path;
                    entry.diffuse_w = int(ip_img.width);
                    entry.diffuse_h = int(ip_img.height);
                }
            }

            if (!cand.spec_path.empty() && detail::read_file_bounded(cand.spec_path, buf)) {
                m3g_image::Image2D sp_img;
                if (m3g_image::parse_image2d(buf.data(), buf.size(), sp_img) &&
                    !sp_img.is_mutable && detail::is_decodable_ipad_format(sp_img.format) &&
                    sp_img.width <= kMaxTextureDim && sp_img.height <= kMaxTextureDim &&
                    detail::same_aspect_ratio(and_img.width, and_img.height, sp_img.width, sp_img.height)) {
                    entry.spec_path = cand.spec_path;
                    entry.spec_w = int(sp_img.width);
                    entry.spec_h = int(sp_img.height);
                }
            }

            if (!entry.diffuse_path.empty() || !entry.spec_path.empty()) {
                if (!entry.diffuse_path.empty()) ++diffuse_count_;
                if (!entry.spec_path.empty()) ++spec_count_;
                entries_[raw_hash] = std::move(entry);
            }
        }
    }

    const Entry* find(std::uint64_t raw_hash64) const {
        if (raw_hash64 == 0) return nullptr;
        auto it = entries_.find(raw_hash64);
        return it == entries_.end() ? nullptr : &it->second;
    }

    std::size_t diffuse_count() const { return diffuse_count_; }
    std::size_t specular_count() const { return spec_count_; }
    bool empty() const { return entries_.empty(); }

private:
    std::unordered_map<std::uint64_t, Entry> entries_;
    std::size_t diffuse_count_ = 0;
    std::size_t spec_count_ = 0;
};

}  // namespace ipad_textures
