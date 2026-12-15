// Pure OpenGL Core Profile compatibility helpers (GL-header free for cross-platform unit tests).
// Keeps GLSL header selection, removed-enum filtering, and legacy texture format expansion
// deterministic and testable without a live GL context.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace render::core_profile {

// GL constants used without requiring <SDL_opengl.h> so tests run asset-free on every platform.
constexpr uint32_t kGlUnsignedByte = 0x1401u;
constexpr uint32_t kGlRed = 0x1903u;
constexpr uint32_t kGlAlpha = 0x1906u;
constexpr uint32_t kGlRgb = 0x1907u;
constexpr uint32_t kGlRgba = 0x1908u;
constexpr uint32_t kGlLuminance = 0x1909u;
constexpr uint32_t kGlLuminanceAlpha = 0x190Au;
constexpr uint32_t kGlAlpha8 = 0x803Cu;
constexpr uint32_t kGlLuminance8 = 0x8040u;
constexpr uint32_t kGlLuminance8Alpha8 = 0x8045u;
constexpr uint32_t kGlRgb8 = 0x8051u;
constexpr uint32_t kGlRgba8 = 0x8058u;
constexpr uint32_t kGlR8 = 0x8229u;
constexpr uint32_t kGlGenerateMipmap = 0x8191u;
constexpr uint32_t kGlTextureCropRectOes = 0x8B9Du;

// Default renderer when "renderer" is unset in port_settings.ini.
// macOS uses Core Profile (Apple Silicon, macOS 15+) and defaults to Native;
// Windows/Linux keep Legacy as the default for low-end GPUs.
inline const char* default_renderer_name(bool core_profile) {
    return core_profile ? "native" : "legacy";
}

// Rewrites a leading `#version 130` directive to `#version 150 core` when running on an
// OpenGL Core Profile context, while leaving Compatibility Profile shaders untouched so
// older OpenGL 3.0/3.1 drivers continue to compile `#version 130`.
inline std::string prepare_shader_source(std::string_view src, bool core_profile) {
    if (!core_profile) return std::string(src);
    constexpr std::string_view kPrefix = "#version 130";
    if (src.size() >= kPrefix.size() && src.substr(0, kPrefix.size()) == kPrefix) {
        size_t rest = kPrefix.size();
        // Ensure we matched the full token (not e.g. "#version 1300").
        if (rest == src.size() || src[rest] == '\n' || src[rest] == '\r' || src[rest] == ' ' || src[rest] == '\t') {
            std::string out;
            out.reserve(src.size() + 6);
            out.append("#version 150 core");
            // Consume any trailing spaces/tabs before the newline on the #version line.
            while (rest < src.size() && (src[rest] == ' ' || src[rest] == '\t')) ++rest;
            out.append(src.substr(rest));
            return out;
        }
    }
    return std::string(src);
}

// OpenGL 4.1 Core Profile strictly rejects line widths > 1.0 (or <= 0) with GL_INVALID_VALUE.
inline float clamp_line_width(float width, bool core_profile) {
    if (core_profile) return 1.0f;
    return width > 0.0f ? width : 1.0f;
}

// Returns true iff `cap` is safe to forward to glEnable/glDisable on OpenGL 4.1 Core Profile.
// Note: GL_CLIP_PLANE0..5 share numeric values (0x3000..0x3005) with GL_CLIP_DISTANCE0..5;
// guest fixed-function clip planes are intentionally NOT forwarded because our shaders do not
// write gl_ClipDistance.
inline bool is_core_enable_cap(uint32_t cap) {
    switch (cap) {
    case 0x0B20u:  // GL_LINE_SMOOTH
    case 0x0B41u:  // GL_POLYGON_SMOOTH
    case 0x0B44u:  // GL_CULL_FACE
    case 0x0B71u:  // GL_DEPTH_TEST
    case 0x0B90u:  // GL_STENCIL_TEST
    case 0x0BD0u:  // GL_DITHER
    case 0x0BE2u:  // GL_BLEND
    case 0x0BF2u:  // GL_COLOR_LOGIC_OP
    case 0x0C11u:  // GL_SCISSOR_TEST
    case 0x2A01u:  // GL_POLYGON_OFFSET_POINT
    case 0x2A02u:  // GL_POLYGON_OFFSET_LINE
    case 0x8037u:  // GL_POLYGON_OFFSET_FILL
    case 0x809Du:  // GL_MULTISAMPLE
    case 0x809Eu:  // GL_SAMPLE_ALPHA_TO_COVERAGE
    case 0x809Fu:  // GL_SAMPLE_ALPHA_TO_ONE
    case 0x80A0u:  // GL_SAMPLE_COVERAGE
        return true;
    default:
        return false;
    }
}

// Returns true iff `target` is valid for glHint on OpenGL 4.1 Core Profile.
inline bool is_core_hint_target(uint32_t target) {
    switch (target) {
    case 0x0C52u:  // GL_LINE_SMOOTH_HINT
    case 0x0C53u:  // GL_POLYGON_SMOOTH_HINT
    case 0x84EFu:  // GL_TEXTURE_COMPRESSION_HINT
    case 0x8B8Bu:  // GL_FRAGMENT_SHADER_DERIVATIVE_HINT
        return true;
    default:
        return false;
    }
}

// Returns true iff `pname` is valid to forward to glTexParameter* on OpenGL 4.1 Core Profile.
inline bool is_core_tex_param(uint32_t pname) {
    return pname != kGlGenerateMipmap && pname != kGlTextureCropRectOes;
}

// Returns true iff `fmt` is a legacy ES 1.1 / GL 2.1 texture format removed in GL 3.2+ Core.
inline bool is_legacy_texture_format(uint32_t fmt) {
    switch (fmt) {
    case kGlAlpha:
    case kGlLuminance:
    case kGlLuminanceAlpha:
    case kGlAlpha8:
    case kGlLuminance8:
    case kGlLuminance8Alpha8:
    case 1u:
    case 2u:
    case 3u:
    case 4u:
        return true;
    default:
        return false;
    }
}

// Remaps removed legacy internal formats for allocation/CopyTexImage2D on Core Profile.
inline uint32_t core_internal_format(uint32_t internal_fmt) {
    if (is_legacy_texture_format(internal_fmt)) return kGlRgba8;
    return internal_fmt;
}

// Expands GL_ALPHA, GL_LUMINANCE, or GL_LUMINANCE_ALPHA (GL_UNSIGNED_BYTE) pixel data into
// tightly-packed RGBA8 for Core Profile upload (glTexImage2D / glTexSubImage2D).
// Respects GL_UNPACK_ALIGNMENT (1, 2, 4, or 8). Returns empty vector on unsupported/invalid input.
inline std::vector<uint8_t> expand_legacy_texture_to_rgba(
    uint32_t fmt, uint32_t type, int width, int height, const uint8_t* src, int unpack_alignment = 4) {
    if (type != kGlUnsignedByte || !src || width <= 0 || height <= 0) return {};
    size_t bpp = 0;
    if (fmt == kGlAlpha || fmt == kGlLuminance) bpp = 1;
    else if (fmt == kGlLuminanceAlpha) bpp = 2;
    else return {};

    const int align = std::max(1, unpack_alignment);
    const size_t row_bytes = size_t(width) * bpp;
    const size_t stride = align > 1 ? ((row_bytes + size_t(align) - 1) & ~size_t(align - 1)) : row_bytes;

    std::vector<uint8_t> rgba(size_t(width) * size_t(height) * 4u);
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = src + size_t(y) * stride;
        uint8_t* dst = rgba.data() + size_t(y) * size_t(width) * 4u;
        if (fmt == kGlAlpha) {
            for (int x = 0; x < width; ++x) {
                dst[x * 4 + 0] = 0;
                dst[x * 4 + 1] = 0;
                dst[x * 4 + 2] = 0;
                dst[x * 4 + 3] = row[x];
            }
        } else if (fmt == kGlLuminance) {
            for (int x = 0; x < width; ++x) {
                const uint8_t l = row[x];
                dst[x * 4 + 0] = l;
                dst[x * 4 + 1] = l;
                dst[x * 4 + 2] = l;
                dst[x * 4 + 3] = 255;
            }
        } else {  // GL_LUMINANCE_ALPHA
            for (int x = 0; x < width; ++x) {
                const uint8_t l = row[x * 2 + 0];
                const uint8_t a = row[x * 2 + 1];
                dst[x * 4 + 0] = l;
                dst[x * 4 + 1] = l;
                dst[x * 4 + 2] = l;
                dst[x * 4 + 3] = a;
            }
        }
    }
    return rgba;
}

// Returns true iff `pname` was removed from glGetIntegerv/glGetFloatv/glGetBooleanv in GL 3.2+ Core.
inline bool is_removed_core_get_pname(uint32_t pname) {
    if (pname >= 0x4000u && pname <= 0x4007u) return true;  // GL_LIGHT0..GL_LIGHT7
    if (pname >= 0x3000u && pname <= 0x3005u) return true;  // GL_CLIP_PLANE0..5
    switch (pname) {
    case 0x0B00u:  // GL_CURRENT_COLOR
    case 0x0B02u:  // GL_CURRENT_NORMAL
    case 0x0B03u:  // GL_CURRENT_TEXTURE_COORDS
    case 0x0B10u:  // GL_POINT_SMOOTH
    case 0x0B12u:  // GL_SMOOTH_POINT_SIZE_RANGE
    case 0x0B13u:  // GL_SMOOTH_POINT_SIZE_GRANULARITY
    case 0x0B50u:  // GL_LIGHTING
    case 0x0B52u:  // GL_LIGHT_MODEL_TWO_SIDE
    case 0x0B53u:  // GL_LIGHT_MODEL_AMBIENT
    case 0x0B54u:  // GL_SHADE_MODEL
    case 0x0B57u:  // GL_COLOR_MATERIAL
    case 0x0B60u:  // GL_FOG
    case 0x0B62u:  // GL_FOG_DENSITY
    case 0x0B63u:  // GL_FOG_START
    case 0x0B64u:  // GL_FOG_END
    case 0x0B65u:  // GL_FOG_MODE
    case 0x0B66u:  // GL_FOG_COLOR
    case 0x0BA0u:  // GL_MATRIX_MODE
    case 0x0BA1u:  // GL_NORMALIZE
    case 0x0BA3u:  // GL_MODELVIEW_STACK_DEPTH
    case 0x0BA4u:  // GL_PROJECTION_STACK_DEPTH
    case 0x0BA5u:  // GL_TEXTURE_STACK_DEPTH
    case 0x0BA6u:  // GL_MODELVIEW_MATRIX
    case 0x0BA7u:  // GL_PROJECTION_MATRIX
    case 0x0BA8u:  // GL_TEXTURE_MATRIX
    case 0x0BC0u:  // GL_ALPHA_TEST
    case 0x0BC1u:  // GL_ALPHA_TEST_FUNC
    case 0x0BC2u:  // GL_ALPHA_TEST_REF
    case 0x0C50u:  // GL_PERSPECTIVE_CORRECTION_HINT
    case 0x0C51u:  // GL_POINT_SMOOTH_HINT
    case 0x0C54u:  // GL_FOG_HINT
    case 0x0D31u:  // GL_MAX_LIGHTS
    case 0x0D32u:  // GL_MAX_CLIP_PLANES
    case 0x0D36u:  // GL_MAX_MODELVIEW_STACK_DEPTH
    case 0x0D38u:  // GL_MAX_PROJECTION_STACK_DEPTH
    case 0x0D39u:  // GL_MAX_TEXTURE_STACK_DEPTH
    case 0x0D52u:  // GL_RED_BITS
    case 0x0D53u:  // GL_GREEN_BITS
    case 0x0D54u:  // GL_BLUE_BITS
    case 0x0D55u:  // GL_ALPHA_BITS
    case 0x0D56u:  // GL_DEPTH_BITS
    case 0x0D57u:  // GL_STENCIL_BITS
    case 0x0DE1u:  // GL_TEXTURE_2D
    case 0x803Au:  // GL_RESCALE_NORMAL
    case 0x8074u:  // GL_VERTEX_ARRAY
    case 0x8075u:  // GL_NORMAL_ARRAY
    case 0x8076u:  // GL_COLOR_ARRAY
    case 0x8078u:  // GL_TEXTURE_COORD_ARRAY
    case 0x8126u:  // GL_POINT_SIZE_MIN
    case 0x8127u:  // GL_POINT_SIZE_MAX
    case 0x8128u:  // GL_POINT_FADE_THRESHOLD_SIZE
    case 0x8129u:  // GL_POINT_DISTANCE_ATTENUATION
    case 0x8192u:  // GL_GENERATE_MIPMAP_HINT
    case 0x846Du:  // GL_ALIASED_POINT_SIZE_RANGE
    case 0x84E1u:  // GL_CLIENT_ACTIVE_TEXTURE
    case 0x84E2u:  // GL_MAX_TEXTURE_UNITS
        return true;
    default:
        return false;
    }
}

// Synthetic integer fallback values for removed ES 1.1 capability/bit-depth queries on Core Profile.
// Returns true if a fallback value was supplied.
inline bool core_fallback_get_int(uint32_t pname, int* out, int& count) {
    count = 1;
    switch (pname) {
    case 0x0D52u:  // GL_RED_BITS
    case 0x0D53u:  // GL_GREEN_BITS
    case 0x0D54u:  // GL_BLUE_BITS
    case 0x0D55u:  // GL_ALPHA_BITS
    case 0x0D57u:  // GL_STENCIL_BITS
        out[0] = 8;
        return true;
    case 0x0D56u:  // GL_DEPTH_BITS
        out[0] = 24;
        return true;
    case 0x0D31u:  // GL_MAX_LIGHTS
        out[0] = 8;
        return true;
    case 0x0D32u:  // GL_MAX_CLIP_PLANES
        out[0] = 6;
        return true;
    case 0x0D36u:  // GL_MAX_MODELVIEW_STACK_DEPTH
        out[0] = 32;
        return true;
    case 0x0D38u:  // GL_MAX_PROJECTION_STACK_DEPTH
    case 0x0D39u:  // GL_MAX_TEXTURE_STACK_DEPTH
        out[0] = 8;
        return true;
    case 0x84E2u:  // GL_MAX_TEXTURE_UNITS
        out[0] = 2;
        return true;
    case 0x846Du:  // GL_ALIASED_POINT_SIZE_RANGE
    case 0x0B12u:  // GL_SMOOTH_POINT_SIZE_RANGE
        out[0] = 1;
        out[1] = 64;
        count = 2;
        return true;
    default:
        return false;
    }
}

}  // namespace render::core_profile
