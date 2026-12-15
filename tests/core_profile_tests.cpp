#include "render/core_profile.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_shader_header_rewrite() {
    using render::core_profile::prepare_shader_source;

    const std::string src = "#version 130\nin vec4 a_pos;\nvoid main() {}\n";
    check(prepare_shader_source(src, false) == src, "compat mode keeps #version 130 unchanged");
    check(prepare_shader_source(src, true) == "#version 150 core\nin vec4 a_pos;\nvoid main() {}\n",
          "core mode rewrites #version 130 to #version 150 core");

    const std::string crlf = "#version 130\r\nvoid main() {}\r\n";
    check(prepare_shader_source(crlf, true) == "#version 150 core\r\nvoid main() {}\r\n",
          "core mode preserves CRLF line endings");

    const std::string trailing_ws = "#version 130   \nvoid main() {}\n";
    check(prepare_shader_source(trailing_ws, true) == "#version 150 core\nvoid main() {}\n",
          "core mode trims trailing spaces after #version 130");

    const std::string already_150 = "#version 150 core\nvoid main() {}\n";
    check(prepare_shader_source(already_150, true) == already_150,
          "already-#version 150 core shader is preserved");

    const std::string fake_1300 = "#version 1300\nvoid main() {}\n";
    check(prepare_shader_source(fake_1300, true) == fake_1300,
          "partial token #version 1300 is not rewritten");
}

void test_legacy_texture_expansion() {
    using namespace render::core_profile;

    check(is_legacy_texture_format(kGlAlpha), "GL_ALPHA is legacy");
    check(is_legacy_texture_format(kGlLuminance), "GL_LUMINANCE is legacy");
    check(is_legacy_texture_format(kGlLuminanceAlpha), "GL_LUMINANCE_ALPHA is legacy");
    check(is_legacy_texture_format(kGlLuminance8), "GL_LUMINANCE8 is legacy");
    check(!is_legacy_texture_format(kGlRgba), "GL_RGBA is core");
    check(!is_legacy_texture_format(kGlRgb), "GL_RGB is core");
    check(!is_legacy_texture_format(kGlRgba8), "GL_RGBA8 is core");
    check(core_internal_format(kGlLuminance) == kGlRgba8, "legacy internal format remaps to GL_RGBA8");
    check(core_internal_format(kGlRgb8) == kGlRgb8, "core internal format preserved");

    // 3x2 GL_ALPHA with default unpack alignment 4 (row stride = 4 bytes, 1 padding byte/row)
    const uint8_t alpha_src[8] = {10, 20, 30, 0xEE, 40, 50, 60, 0xFF};
    auto a_rgba = expand_legacy_texture_to_rgba(kGlAlpha, kGlUnsignedByte, 3, 2, alpha_src, 4);
    check(a_rgba.size() == 3 * 2 * 4, "GL_ALPHA output size");
    const uint8_t alpha_exp[24] = {
        0, 0, 0, 10,  0, 0, 0, 20,  0, 0, 0, 30,
        0, 0, 0, 40,  0, 0, 0, 50,  0, 0, 0, 60,
    };
    check(a_rgba.size() == sizeof(alpha_exp) && std::memcmp(a_rgba.data(), alpha_exp, sizeof(alpha_exp)) == 0,
          "GL_ALPHA expands to (0,0,0,A) respecting unpack alignment");

    // 2x2 GL_LUMINANCE with unpack alignment 1
    const uint8_t luma_src[4] = {0, 128, 255, 64};
    auto l_rgba = expand_legacy_texture_to_rgba(kGlLuminance, kGlUnsignedByte, 2, 2, luma_src, 1);
    const uint8_t luma_exp[16] = {
        0, 0, 0, 255,       128, 128, 128, 255,
        255, 255, 255, 255, 64, 64, 64, 255,
    };
    check(l_rgba.size() == sizeof(luma_exp) && std::memcmp(l_rgba.data(), luma_exp, sizeof(luma_exp)) == 0,
          "GL_LUMINANCE expands to (L,L,L,255)");

    // 3x2 GL_LUMINANCE_ALPHA with unpack alignment 4 (row_bytes = 6, stride = 8)
    const uint8_t la_src[16] = {
        11, 22,  33, 44,  55, 66,  0xAA, 0xBB,
        77, 88,  99, 100, 111, 122, 0xCC, 0xDD,
    };
    auto la_rgba = expand_legacy_texture_to_rgba(kGlLuminanceAlpha, kGlUnsignedByte, 3, 2, la_src, 4);
    const uint8_t la_exp[24] = {
        11, 11, 11, 22,    33, 33, 33, 44,     55, 55, 55, 66,
        77, 77, 77, 88,    99, 99, 99, 100,    111, 111, 111, 122,
    };
    check(la_rgba.size() == sizeof(la_exp) && std::memcmp(la_rgba.data(), la_exp, sizeof(la_exp)) == 0,
          "GL_LUMINANCE_ALPHA expands to (L,L,L,A) respecting unpack alignment");

    // Invalid inputs return empty
    check(expand_legacy_texture_to_rgba(kGlRgba, kGlUnsignedByte, 2, 2, la_src, 4).empty(),
          "non-legacy format returns empty");
    check(expand_legacy_texture_to_rgba(kGlAlpha, kGlUnsignedByte, 0, 2, alpha_src, 4).empty(),
          "zero width returns empty");
    check(expand_legacy_texture_to_rgba(kGlAlpha, kGlUnsignedByte, 2, 2, nullptr, 4).empty(),
          "null source returns empty");
}

void test_caps_hints_queries_and_policies() {
    using namespace render::core_profile;

    // Enable caps
    check(is_core_enable_cap(0x0BE2u), "GL_BLEND allowed in Core");
    check(is_core_enable_cap(0x0B71u), "GL_DEPTH_TEST allowed in Core");
    check(is_core_enable_cap(0x0C11u), "GL_SCISSOR_TEST allowed in Core");
    check(is_core_enable_cap(0x0B44u), "GL_CULL_FACE allowed in Core");
    check(is_core_enable_cap(0x8037u), "GL_POLYGON_OFFSET_FILL allowed in Core");
    check(!is_core_enable_cap(0x0DE1u), "GL_TEXTURE_2D blocked in Core");
    check(!is_core_enable_cap(0x0B50u), "GL_LIGHTING blocked in Core");
    check(!is_core_enable_cap(0x0B60u), "GL_FOG blocked in Core");
    check(!is_core_enable_cap(0x0BC0u), "GL_ALPHA_TEST blocked in Core");
    check(!is_core_enable_cap(0x0B57u), "GL_COLOR_MATERIAL blocked in Core");
    check(!is_core_enable_cap(0x3000u), "GL_CLIP_PLANE0 blocked in Core");

    // Hints
    check(is_core_hint_target(0x0C52u), "GL_LINE_SMOOTH_HINT allowed");
    check(!is_core_hint_target(0x0C50u), "GL_PERSPECTIVE_CORRECTION_HINT blocked");
    check(!is_core_hint_target(0x0C54u), "GL_FOG_HINT blocked");
    check(!is_core_hint_target(0x8192u), "GL_GENERATE_MIPMAP_HINT blocked");

    // Tex params
    check(!is_core_tex_param(kGlGenerateMipmap), "GL_GENERATE_MIPMAP blocked");
    check(!is_core_tex_param(kGlTextureCropRectOes), "GL_TEXTURE_CROP_RECT_OES blocked");
    check(is_core_tex_param(0x2801u), "GL_TEXTURE_MIN_FILTER allowed");

    // Removed get pnames & fallbacks
    check(is_removed_core_get_pname(0x0BA6u), "GL_MODELVIEW_MATRIX removed");
    check(is_removed_core_get_pname(0x0B53u), "GL_LIGHT_MODEL_AMBIENT removed");
    check(is_removed_core_get_pname(0x0D56u), "GL_DEPTH_BITS removed");
    check(!is_removed_core_get_pname(0x0D33u), "GL_MAX_TEXTURE_SIZE allowed");

    int vals[4] = {};
    int count = 0;
    check(core_fallback_get_int(0x0D56u, vals, count) && count == 1 && vals[0] == 24,
          "GL_DEPTH_BITS fallback is 24");
    check(core_fallback_get_int(0x0D57u, vals, count) && count == 1 && vals[0] == 8,
          "GL_STENCIL_BITS fallback is 8");
    check(core_fallback_get_int(0x846Du, vals, count) && count == 2 && vals[0] == 1 && vals[1] == 64,
          "GL_ALIASED_POINT_SIZE_RANGE fallback is [1, 64]");

    // Line width clamping
    check(clamp_line_width(3.0f, true) == 1.0f, "Core Profile clamps line width to 1.0");
    check(clamp_line_width(0.0f, true) == 1.0f, "Core Profile clamps 0 line width to 1.0");
    check(clamp_line_width(3.0f, false) == 3.0f, "Compat preserves line width > 1.0");

    // Default renderer policy
    check(std::string(default_renderer_name(true)) == "native", "Core Profile defaults to native");
    check(std::string(default_renderer_name(false)) == "legacy", "Compat Profile defaults to legacy");
}

}  // namespace

int main() {
    test_shader_header_rewrite();
    test_legacy_texture_expansion();
    test_caps_hints_queries_and_policies();
    if (g_failures) {
        std::fprintf(stderr, "%d core_profile test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("core_profile tests passed\n");
    return 0;
}
