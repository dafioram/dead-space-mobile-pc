#include "render/lighting_math.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

using namespace render::lighting_math;

int g_failed = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        g_failed++;
    }
}

void test_distance_falloff() {
    const float r = 3.2f;
    check(std::fabs(distance_attenuation(0.0f, r) - 1.0f) < 1e-6f, "falloff at d=0 is 1");
    check(distance_attenuation(r * r, r) == 0.0f, "falloff at d=r is 0");
    check(distance_attenuation((r + 1.0f) * (r + 1.0f), r) == 0.0f, "falloff beyond r is 0");
    check(distance_attenuation(1.0f, 0.0f) == 0.0f, "falloff with zero radius is 0");

    // Strictly monotonic and tighter mid-range pool than legacy (1 - u)^2.
    float prev = 1.0f;
    for (int i = 1; i <= 10; i++) {
        float frac = float(i) / 10.0f;
        float att = distance_attenuation((frac * r) * (frac * r), r);
        check(att < prev, "falloff decreases monotonically");
        prev = att;
    }
    float mid = distance_attenuation((0.5f * r) * (0.5f * r), r);
    float legacy_mid_sq = (1.0f - 0.25f) * (1.0f - 0.25f);
    check(mid * mid < legacy_mid_sq - 0.10f, "mid-range falloff pool is tighter than legacy (1-u)^2");
}

void test_dark_and_bright_compression() {
    const Vec3 white{1.0f, 1.0f, 1.0f};
    // Dark rooms now compress overlapping lamps instead of scaling linearly forever.
    Vec3 one_dark = compress_diffuse({0.5f, 0.5f, 0.5f}, white, 0.0f);
    Vec3 ten_dark = compress_diffuse({5.0f, 5.0f, 5.0f}, white, 0.0f);
    check(one_dark.r > 0.35f && one_dark.r < 0.45f, "single lamp in dark room retains punch");
    check(ten_dark.r < 2.0f, "ten overlapping lamps in dark room are bounded");
    check(ten_dark.r > one_dark.r, "more light still reads brighter than one lamp");

    // Bright rooms compress more strongly so white corridors do not double-light.
    Vec3 ten_bright = compress_diffuse({5.0f, 5.0f, 5.0f}, white, 1.0f);
    check(ten_bright.r < 0.72f, "bright room multi-lamp diffuse stays tightly bounded");
    check(ten_bright.r < ten_dark.r * 0.5f, "bright room compresses more aggressively than dark room");
}

void test_specular_compression_and_hue() {
    const Vec3 white{1.0f, 1.0f, 1.0f};
    const Vec3 mid_metal{0.35f, 0.35f, 0.35f};
    // Subtle glint stays visible while extreme overlap never clips flat.
    Vec3 subtle = compress_specular({0.25f, 0.25f, 0.25f}, white, mid_metal, 0.4f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    Vec3 heavy = compress_specular({8.0f, 8.0f, 8.0f}, white, mid_metal, 0.76f, kSpecScale[3], 1.5f, 0.0f, 1.0f);
    check(subtle.r > 0.03f, "subtle specular glint remains visible");
    check(heavy.r < 0.56f, "extreme overlapping specular is bounded below 0.56");

    // Specular scales with u_lgain on Low/Medium and caps cleanly on High.
    Vec3 sp_low = compress_specular({1.0f, 1.0f, 1.0f}, white, mid_metal, 0.5f, kSpecScale[2], 0.6f, 0.0f, 1.0f);
    Vec3 sp_med = compress_specular({1.0f, 1.0f, 1.0f}, white, mid_metal, 0.5f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    Vec3 sp_high = compress_specular({1.0f, 1.0f, 1.0f}, white, mid_metal, 0.5f, kSpecScale[2], 1.5f, 0.0f, 1.0f);
    Vec3 sp_cap = compress_specular({1.0f, 1.0f, 1.0f}, white, mid_metal, 0.5f, kSpecScale[2], 2.5f, 0.0f, 1.0f);
    check(sp_low.r < sp_med.r, "Low dynamic lights softens specular");
    check(sp_high.r > sp_med.r, "High dynamic lights boosts specular gently");
    check(std::fabs(sp_high.r - sp_cap.r) < 1e-6f, "specular u_lgain factor caps cleanly");

    // Coloured specular on neutral metal keeps exact channel ratios.
    Vec3 orange{1.0f, 0.4f, 0.1f};
    Vec3 sp_col = compress_specular(orange * 6.0f, white, mid_metal, 0.7f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    check(std::fabs(sp_col.g / sp_col.r - 0.4f) < 1e-5f, "specular compression preserves green/red hue");
    check(std::fabs(sp_col.b / sp_col.r - 0.1f) < 1e-5f, "specular compression preserves blue/red hue");

    // Weathered bronze armor tints white specular warmly instead of reading as untinted plastic.
    Vec3 bronze{0.45f, 0.30f, 0.20f};
    Vec3 sp_bronze = compress_specular({1.0f, 1.0f, 1.0f}, white, bronze, 0.5f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    check(sp_bronze.r > sp_bronze.g && sp_bronze.g > sp_bronze.b, "specular picks up subtle surface tint on bronze armor");

    // Bright painted wall in a dark-average corridor (bright=0) still backs off locally.
    Vec3 bright_wall{0.82f, 0.82f, 0.82f};
    Vec3 sp_dark_wall = compress_specular({2.0f, 2.0f, 2.0f}, white, mid_metal, 0.5f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    Vec3 sp_bright_wall = compress_specular({2.0f, 2.0f, 2.0f}, white, bright_wall, 0.5f, kSpecScale[2], 1.0f, 0.0f, 1.0f);
    check(sp_bright_wall.r < sp_dark_wall.r * 0.65f, "locally bright wall backs off specular even when frame average is dark");
}

void test_smooth_headroom_and_no_washout() {
    const Vec3 white{1.0f, 1.0f, 1.0f};
    // Bright corridor wall (01_gov_02 style): c0=0.65, barely dimmed c_base=0.64, heavy multi-lamp overlap.
    Vec3 c0{0.65f, 0.65f, 0.65f};
    Vec3 c_base{0.64f, 0.64f, 0.64f};
    Vec3 out = compose_dynamic_lighting(c_base, c0, {3.0f, 3.0f, 3.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f},
                                        white, 0.35f, 0.7f, 1.0f, 0.6f, 1.0f, 1.0f);
    check(out.r < 0.72f, "bright white corridor wall stays near baked brightness instead of washing out");

    // Already-bright lamp face (c0 >= 0.92) gains zero extra light.
    Vec3 lamp{0.96f, 0.96f, 0.96f};
    Vec3 lamp_out = compose_dynamic_lighting(lamp, lamp, {4.0f, 4.0f, 4.0f}, {1.0f, 1.0f, 1.0f}, {4.0f, 4.0f, 4.0f},
                                             white, 0.9f, 0.7f, 1.0f, 0.95f, 0.0f, 1.0f);
    check(std::fabs(lamp_out.r - lamp.r) < 1e-6f, "already-bright lamp face is untouched");

    // Strictly monotonic without flat-top clipping even under extreme specular/diffuse load.
    Vec3 mid_c0{0.45f, 0.45f, 0.45f};
    Vec3 mid_base{0.315f, 0.315f, 0.315f};
    Vec3 v1 = compose_dynamic_lighting(mid_base, mid_c0, {1.0f, 1.0f, 1.0f}, {}, {1.0f, 1.0f, 1.0f},
                                       white, 0.4f, 0.7f, 1.0f, 0.6f, 0.0f, 1.0f);
    Vec3 v2 = compose_dynamic_lighting(mid_base, mid_c0, {2.0f, 2.0f, 2.0f}, {}, {2.5f, 2.5f, 2.5f},
                                       white, 0.4f, 0.7f, 1.0f, 0.6f, 0.0f, 1.0f);
    Vec3 v3 = compose_dynamic_lighting(mid_base, mid_c0, {6.0f, 6.0f, 6.0f}, {}, {8.0f, 8.0f, 8.0f},
                                       white, 0.4f, 0.7f, 1.0f, 0.6f, 0.0f, 1.0f);
    check(v1.r < v2.r && v2.r < v3.r, "headroom rolloff stays strictly monotonic instead of flat-topping");
    check(v3.r < kHighlightCeiling, "rolloff approaches ceiling asymptotically without clipping");

    // Dark corridor weapon flash still clearly lights up a dark floor while preserving orange hue.
    Vec3 floor_c0{0.20f, 0.20f, 0.20f};
    Vec3 floor_base{0.14f, 0.14f, 0.14f};
    Vec3 flash = compose_dynamic_lighting(floor_base, floor_c0, {2.5f, 1.0f, 0.25f}, {}, {1.2f, 0.48f, 0.12f},
                                          white, 0.25f, 0.7f, 1.0f, 0.6f, 0.0f, 1.0f);
    check(flash.r > floor_base.r + 0.10f, "weapon flash visibly illuminates dark floor");
    check(flash.r > flash.g && flash.g > flash.b, "weapon flash preserves warm orange hue");

    // Dark hallucination tint (tl = 0.25) respects tinted ceiling.
    Vec3 dark_tint{0.25f, 0.10f, 0.10f};
    Vec3 tinted = compose_dynamic_lighting({0.05f, 0.02f, 0.02f}, {0.08f, 0.03f, 0.03f}, {5.0f, 5.0f, 5.0f}, {},
                                           {5.0f, 5.0f, 5.0f}, dark_tint, 0.8f, 0.7f, 1.0f, 0.95f, 0.0f, 0.25f);
    check(tinted.r <= kHighlightCeiling * 0.25f + 1e-5f, "dark world tint respects scaled highlight ceiling");
}

void test_gloss_and_specular_lobe() {
    // Fallback gloss stays well below mirror even on white painted walls, and keeps cloth/skin matte.
    float dark_cloth = fallback_gloss({0.12f, 0.10f, 0.09f});
    float red_blood = fallback_gloss({0.50f, 0.05f, 0.05f});
    float grey_wall = fallback_gloss({0.45f, 0.48f, 0.45f});
    float armor = fallback_gloss({0.65f, 0.60f, 0.55f});
    float white_wall = fallback_gloss({0.90f, 0.90f, 0.90f});
    check(dark_cloth < 0.08f, "dark cloth fallback gloss stays low");
    check(red_blood < grey_wall, "saturated surfaces have less fallback gloss than neutral metal");
    check(grey_wall > 0.12f && grey_wall < 0.25f, "mid-grey industrial wall has restrained sheen");
    check(armor > grey_wall && armor < 0.34f, "neutral armor plates stay brushed rather than chrome");
    check(white_wall <= 0.40f, "white painted wall fallback gloss never approaches mirror");

    // Authored iPad specular map preserves strong matte-vs-metallic contrast without overshooting.
    float ip_zero = authored_gloss(0.0f);
    float ip_matte = authored_gloss(0.15f);
    float ip_metal = authored_gloss(0.80f);
    float ip_peak = authored_gloss(1.0f);
    check(ip_zero == 0.0f, "authored spec map 0 is strictly matte");
    check(ip_matte < 0.04f, "authored low spec map suppresses noise on matte cloth/rust");
    check(ip_metal > white_wall, "authored high spec map shines clearly above fallback ceiling");
    check(ip_peak <= 0.80f, "authored peak spec map stays well below 1.0");
    check(ip_metal / std::max(ip_matte, 1e-4f) > 14.0f, "authored spec map preserves strong material separation");

    // Gloss-responsive Blinn-Phong exponent tightens specular peaks on shiny surfaces.
    check(specular_exponent(0.0f) == kSpecExpMin, "matte exponent starts at kSpecExpMin");
    check(specular_exponent(1.0f) == kSpecExpMax, "glossy exponent reaches kSpecExpMax");
    check(specular_exponent(ip_metal) > specular_exponent(grey_wall), "metallic surfaces get tighter specular lobe");
    check(kSpecScale[0] == 0.0f && kSpecScale[1] < kSpecScale[2] && kSpecScale[2] < kSpecScale[3] && kSpecScale[3] <= 1.0f,
          "kSpecScale levels are strictly increasing and bounded");
}

void test_bloom_size() {
    const auto is = [](int w, int h, int level, int rw, int rh) {
        const auto s = bloom_size(w, h, level);
        check(s.w == rw && s.h == rh, "bloom level size");
    };
    is(1280, 720, 0, 640, 360), is(1280, 720, 2, 160, 90);  // up to 1080p: halves, as ever
    is(1920, 1080, 0, 960, 540), is(1920, 1080, 2, 240, 135);
    is(2560, 1440, 0, 960, 540), is(3840, 2160, 0, 960, 540), is(3840, 2160, 2, 240, 135);
    is(3440, 1440, 0, 1290, 540), is(7680, 4320, 1, 480, 270);
    is(1, 1, 2, 1, 1);
}

void test_bloom_bright_room_control() {
    // Ordinary bright painted corridor walls (<= 0.80) extract zero bloom;
    // emissive lamps, holograms, and weapon flashes (>= 0.95) retain strong bloom.
    check(bloom_extract_weight(0.75f) == 0.0f, "0.75 wall extracts zero bloom");
    check(bloom_extract_weight(0.80f) == 0.0f, "0.80 wall extracts zero bloom");
    check(bloom_extract_weight(0.84f) < 0.15f, "0.84 wall extracts minimal bloom");
    check(bloom_extract_weight(0.96f) > 0.85f, "emissive lamp/RIG at 0.96 retains strong bloom");
    check(bloom_extract_weight(1.00f) == 1.0f, "peak emissive extracts full bloom");

    // Dark rooms keep full bloom; bright white rooms attenuate bloom gently.
    check(std::fabs(bloom_room_scale(0.0f) - 1.0f) < 1e-6f, "dark room keeps 100% bloom");
    check(std::fabs(bloom_room_scale(1.0f) - kBloomBrightRoomScale) < 1e-6f, "bright room attenuates bloom");
    check(bloom_room_scale(1.0f) < bloom_room_scale(0.0f), "bright room bloom is calmer than dark room");
}

void test_local_diffuse_backoff_and_highlight_knee() {
    const Vec3 white{1.0f, 1.0f, 1.0f};
    // Locally bright painted wall in a dark-foreground frame (bright=0) stays restrained.
    Vec3 dark_patch = compress_diffuse({4.0f, 4.0f, 4.0f}, white, 0.0f, 0.0f);
    Vec3 bright_patch = compress_diffuse({4.0f, 4.0f, 4.0f}, white, 0.0f, 0.9f);
    check(bright_patch.r < dark_patch.r * 0.65f, "locally bright wall compresses diffuse even when frame average is dark");

    Vec3 wall_c0{0.75f, 0.75f, 0.75f};
    Vec3 wall_base{0.72f, 0.72f, 0.72f};
    Vec3 wall_out = compose_dynamic_lighting(wall_base, wall_c0, {4.0f, 4.0f, 4.0f}, {}, {2.0f, 2.0f, 2.0f},
                                             white, 0.35f, 0.7f, 1.0f, kSpecScale[2], 0.0f, 1.0f);
    check(wall_out.r < 0.78f, "bright wall in dark-foreground shot does not blow out");

    // Highlight-only soft knee leaves shadows and midtones bit-for-bit untouched.
    Vec3 shadow{0.18f, 0.14f, 0.12f};
    Vec3 midtone{0.55f, 0.50f, 0.45f};
    Vec3 edge{kHighlightKneeStart, 0.40f, 0.30f};
    Vec3 k_shadow = soft_highlight_knee(shadow, 1.0f);
    Vec3 k_mid = soft_highlight_knee(midtone, 1.0f);
    Vec3 k_edge = soft_highlight_knee(edge, 1.0f);
    check(k_shadow.r == shadow.r && k_shadow.g == shadow.g && k_shadow.b == shadow.b, "knee leaves shadows untouched");
    check(k_mid.r == midtone.r && k_mid.g == midtone.g && k_mid.b == midtone.b, "knee leaves midtones untouched");
    check(k_edge.r == edge.r && k_edge.g == edge.g && k_edge.b == edge.b, "knee is continuous at threshold");

    // Glaring highlights compress strictly monotonically without clipping and preserve hue.
    Vec3 h1 = soft_highlight_knee({0.85f, 0.85f, 0.85f}, 1.0f);
    Vec3 h2 = soft_highlight_knee({0.95f, 0.95f, 0.95f}, 1.0f);
    Vec3 h3 = soft_highlight_knee({1.00f, 1.00f, 1.00f}, 1.0f);
    check(h1.r > kHighlightKneeStart && h1.r < 0.85f, "0.85 glare is gently compressed");
    check(h1.r < h2.r && h2.r < h3.r && h3.r < 0.90f, "glaring white rolls off monotonically below blinding 1.0");

    Vec3 warm_glare{1.0f, 0.6f, 0.2f};
    Vec3 warm_out = soft_highlight_knee(warm_glare, 1.0f);
    check(std::fabs(warm_out.g / warm_out.r - 0.6f) < 1e-5f, "knee preserves green/red hue");
    check(std::fabs(warm_out.b / warm_out.r - 0.2f) < 1e-5f, "knee preserves blue/red hue");

    // Dark world tint scales knee proportionally.
    Vec3 tinted_hi = soft_highlight_knee({0.25f, 0.10f, 0.10f}, 0.25f);
    check(tinted_hi.r < 0.23f && tinted_hi.r > kHighlightKneeStart * 0.25f, "knee scales cleanly under dark world tint");
}

void test_temporal_smoothing_and_frustum_fade() {
    // Exposure smoothing snaps on reset / long pause, holds on zero-dt, and is frame-rate independent.
    check(exposure_alpha(16.0f, true) == 1.0f, "exposure alpha snaps on reset");
    check(exposure_alpha(0.0f, true) == 1.0f, "exposure alpha snaps on reset even at zero dt");
    check(exposure_alpha(0.0f, false) == 0.0f, "exposure alpha holds steady on same-ms tick");
    check(exposure_alpha(600.0f, false) == 1.0f, "exposure alpha snaps after long pause");
    float a72 = exposure_alpha(13.8889f, false);
    float a144 = exposure_alpha(6.94445f, false);
    check(a144 > 0.0f && a144 < 0.03f, "144 FPS step changes exposure gently per frame");
    float two_steps = 1.0f - (1.0f - a144) * (1.0f - a144);
    check(std::fabs(two_steps - a72) < 1e-5f, "exponential exposure smoothing is frame-rate independent");

    // Panel glow fade ramps smoothly up and down.
    float w = 0.0f;
    w = fade_step(w, 1.0f, 90.0f, kGlowFadeInMs, kGlowFadeOutMs);
    check(std::fabs(w - 0.5f) < 1e-5f, "half fade-in reaches 0.5");
    w = fade_step(w, 1.0f, 200.0f, kGlowFadeInMs, kGlowFadeOutMs);
    check(w == 1.0f, "full fade-in clamps at 1.0");
    w = fade_step(w, 0.0f, 175.0f, kGlowFadeInMs, kGlowFadeOutMs);
    check(std::fabs(w - 0.5f) < 1e-5f, "half fade-out reaches 0.5");
    w = fade_step(w, 0.0f, 300.0f, kGlowFadeInMs, kGlowFadeOutMs);
    check(w == 0.0f, "full fade-out clamps at 0.0");

    // Frustum fade is 1 inside, strictly monotonic across the margin, and 0 beyond margin.
    const float r = 3.2f, px = 1.2f, py = 2.1f;
    check(frustum_fade(0.0f, 0.0f, -5.0f, r, px, py) == 1.0f, "centered light in front of camera has fade 1.0");
    float behind_near = frustum_fade(0.0f, 0.0f, r + 0.1f, r, px, py);
    float behind_mid = frustum_fade(0.0f, 0.0f, r + kFrustumFadeMargin * 0.5f, r, px, py);
    float behind_far = frustum_fade(0.0f, 0.0f, r + kFrustumFadeMargin + 0.05f, r, px, py);
    check(behind_near > behind_mid && behind_mid > 0.0f && behind_far == 0.0f,
          "light behind camera fades smoothly across margin");

    // Horizontal frustum edge fade at depth = 5.0 (x_edge = (5 + r*(px+1)) / px).
    float x_edge = (5.0f + r * (px + 1.0f)) / px;
    float side_in = frustum_fade(x_edge - 0.05f, 0.0f, -5.0f, r, px, py);
    float side_mid = frustum_fade(x_edge + kFrustumFadeMargin * 0.5f * (px + 1.0f) / px, 0.0f, -5.0f, r, px, py);
    float side_out = frustum_fade(x_edge + (kFrustumFadeMargin + 0.05f) * (px + 1.0f) / px, 0.0f, -5.0f, r, px, py);
    check(side_in == 1.0f && side_mid > 0.3f && side_mid < 0.7f && side_out == 0.0f,
          "light crossing side frustum edge fades smoothly instead of popping");
}

}  // namespace

int main() {
    test_distance_falloff();
    test_dark_and_bright_compression();
    test_specular_compression_and_hue();
    test_smooth_headroom_and_no_washout();
    test_gloss_and_specular_lobe();
    test_bloom_size();
    test_bloom_bright_room_control();
    test_local_diffuse_backoff_and_highlight_knee();
    test_temporal_smoothing_and_frustum_fade();
    if (g_failed) {
        std::fprintf(stderr, "native_lighting_tests: %d failure(s)\n", g_failed);
        return 1;
    }
    std::printf("native_lighting_tests: all passed\n");
    return 0;
}
