#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace render::lighting_math {

// Shared constants and reference math mirroring the native renderer's post-pass
// lighting shader (kFinalFS in src/render/native.cpp). Keeping the formulas in a
// pure, GL-free header lets unit tests validate compression, falloff, gloss, and
// highlight-rolloff regimes without requiring an OpenGL context or game assets.

constexpr float kFalloffShape = 1.5f;
constexpr float kDiffuseCompressDark = 0.45f;
constexpr float kDiffuseCompressBright = 1.40f;
constexpr float kDiffuseGainBright = 0.18f;
constexpr float kSpecCompressDark = 1.75f;
constexpr float kSpecCompressBright = 2.60f;
constexpr float kSpecLightGainMax = 1.15f;
constexpr float kSpecSurfaceTintMix = 0.40f;
constexpr float kSpecLocalBrightBackoff = 0.55f;
constexpr float kAddShoulderDark = 0.50f;
constexpr float kAddShoulderBright = 0.24f;
constexpr float kHighlightCeiling = 0.92f;
constexpr float kSpecExpMin = 48.0f;
constexpr float kSpecExpMax = 80.0f;
constexpr std::array<float, 4> kSpecScale = {0.0f, 0.22f, 0.42f, 0.72f};
constexpr float kBloomThresholdLo = 0.80f;
constexpr float kBloomThresholdHi = 1.00f;
constexpr float kBloomBrightRoomScale = 0.65f;

struct Vec3 {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float edge0, float edge1, float x) {
    float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}
inline float max3(Vec3 c) { return std::max(c.r, std::max(c.g, c.b)); }
inline float min3(Vec3 c) { return std::min(c.r, std::min(c.g, c.b)); }

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
inline Vec3 operator*(Vec3 a, Vec3 b) { return {a.r * b.r, a.g * b.g, a.b * b.b}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.r * s, a.g * s, a.b * s}; }

// Smoothly windowed inverse-square-shaped attenuation factor (before squaring).
// Returns 1 at d = 0, exact 0 at d >= r, and tighter mid-range pools than (1 - d^2/r^2).
inline float distance_attenuation(float dist_sq, float radius) {
    if (radius <= 0.0f) return 0.0f;
    float r2 = radius * radius;
    if (dist_sq <= 0.0f) return 1.0f;
    if (dist_sq >= r2) return 0.0f;
    float u = dist_sq / r2;
    return clamp01(1.0f - u) / std::sqrt(1.0f + kFalloffShape * u);
}

// Always-on hue-preserving compression for accumulated diffuse point-light sum.
inline Vec3 compress_diffuse(Vec3 sum, Vec3 tint, float bright) {
    Vec3 lit = sum * tint;
    float m = max3(lit);
    float k = mixf(kDiffuseCompressDark, kDiffuseCompressBright, clamp01(bright));
    return lit * (1.0f / (1.0f + k * m));
}

// Tints specular slightly toward the surface colour so weathered metal reads as
// brushed/scuffed metal rather than untinted wet plastic.
inline Vec3 specular_surface_tint(Vec3 c0) {
    float denom = std::max(max3(c0), 0.15f);
    return {
        mixf(1.0f, c0.r / denom, kSpecSurfaceTintMix),
        mixf(1.0f, c0.g / denom, kSpecSurfaceTintMix),
        mixf(1.0f, c0.b / denom, kSpecSurfaceTintMix),
    };
}

// Separate hue-preserving compression for accumulated Blinn-Phong specular light,
// responsive to u_lgain, lightly surface-tinted, and backed off on locally bright
// painted surfaces even when the overall frame average is dark.
inline Vec3 compress_specular(Vec3 spec, Vec3 tint, Vec3 c0, float gloss, float u_spec, float u_lgain, float bright,
                              float tl) {
    float lg = std::clamp(u_lgain, 0.0f, kSpecLightGainMax);
    float local_hi = smoothstep(0.50f, 0.90f, max3(c0) / std::max(tl, 0.02f));
    float local_scale = 1.0f - kSpecLocalBrightBackoff * local_hi;
    Vec3 st = specular_surface_tint(c0);
    Vec3 sp = spec * tint * st * (gloss * u_spec * lg * local_scale);
    float m = max3(sp);
    float k = mixf(kSpecCompressDark, kSpecCompressBright, std::max(clamp01(bright), local_hi));
    return sp * (1.0f / (1.0f + k * m));
}

// Smooth asymptotic shoulder on combined added lighting (replaces hard min(add, 0.45)).
inline Vec3 shoulder_add(Vec3 add, float bright, float tl) {
    float cap = mixf(kAddShoulderDark, kAddShoulderBright, clamp01(bright)) * tl;
    float m = max3(add);
    if (m <= 1e-5f || cap <= 1e-5f) return {0.0f, 0.0f, 0.0f};
    return add * (cap / (cap + m));
}

// Hue-preserving smooth headroom rolloff: approaches max(max(c0), 0.92 * tl)
// asymptotically without creating flat clipped plateaus or shifting light hue.
inline Vec3 apply_lit_headroom(Vec3 c_base, Vec3 c0, Vec3 add_soft, float tl) {
    float max_c0 = max3(c0);
    float room = clamp01(1.0f - max_c0 / tl);
    Vec3 gain = add_soft * (room * room);
    float max_c = max3(c_base);
    float avail = std::max(std::max(max_c0, kHighlightCeiling * tl) - max_c, 0.0f);
    float g_max = max3(gain);
    if (avail <= 1e-4f || g_max <= 1e-4f) return c_base;
    float scale = avail / (avail + g_max);
    return c_base + gain * scale;
}

// Restrained fallback gloss when no authored iPad specular map is bound:
// painted walls and mid-grey metal stay well below chrome, while dark or
// strongly coloured surfaces (cloth, flesh) remain mostly matte.
inline float fallback_gloss(Vec3 c) {
    float mx = max3(c);
    float mn = min3(c);
    float sat = (mx - mn) / std::max(mx, 0.05f);
    return (0.04f + 0.34f * smoothstep(0.10f, 0.85f, mx)) * (1.0f - 0.70f * sat);
}

// Authored iPad 2 specular map shaping: preserves strong separation between
// matte surfaces (low mask values) and polished armour/visor highlights without
// overdriving specular or invoking pow(0, y).
inline float authored_gloss(float spec_map_value) {
    float sm = clamp01(spec_map_value);
    return sm * (0.15f + 0.85f * sm) * 0.76f;
}

// Gloss-responsive Blinn-Phong exponent: tighter specular peaks on shiny metal,
// calmer response on matte surfaces.
inline float specular_exponent(float gloss) {
    return mixf(kSpecExpMin, kSpecExpMax, clamp01(gloss));
}

// Bright-pass bloom weight matching kBrightFS: ignores ordinary light-coloured
// painted walls while preserving full bloom on emissive fixtures, RIG bars, and flashes.
inline float bloom_extract_weight(float max_channel) {
    return smoothstep(kBloomThresholdLo, kBloomThresholdHi, max_channel);
}

// Room-brightness bloom attenuation matching kFinalFS: keeps dark corridors
// atmospheric while preventing milky haze in already-bright rooms.
inline float bloom_room_scale(float bright) {
    return mixf(1.0f, kBloomBrightRoomScale, clamp01(bright));
}

// Full diffuse + specular composition stage matching kFinalFS.
inline Vec3 compose_dynamic_lighting(Vec3 c_base, Vec3 c0, Vec3 sum, Vec3 spot, Vec3 spec, Vec3 tint, float gloss,
                                     float u_env, float u_lgain, float u_spec, float bright, float tl) {
    float luma = c_base.r * 0.35f + c_base.g * 0.45f + c_base.b * 0.20f;
    Vec3 lit = compress_diffuse(sum, tint, bright);
    float b = clamp01(bright);
    float diff_scale = mixf(1.2f + 2.2f * (1.0f - u_env), kDiffuseGainBright, b);
    float diff_floor = mixf(0.03f, 0.004f, b);
    Vec3 diff_term = {
        lit.r * (c0.r * diff_scale + diff_floor),
        lit.g * (c0.g * diff_scale + diff_floor),
        lit.b * (c0.b * diff_scale + diff_floor),
    };
    Vec3 spot_term = spot * (tl * (luma * 1.6f + mixf(0.07f, 0.02f, b) * tl));
    Vec3 diff_add = (diff_term + spot_term) * u_lgain;
    Vec3 sp = compress_specular(spec, tint, c0, gloss, u_spec, u_lgain, b, tl);
    Vec3 add_soft = shoulder_add(diff_add + sp, b, tl);
    return apply_lit_headroom(c_base, c0, add_soft, tl);
}

}  // namespace render::lighting_math
