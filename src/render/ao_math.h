#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace render::ao_math {

// Half-resolution AO target dimensions and reference math mirroring kAoFS,
// kAoBlurFS, and the depth-aware bilateral upsample in kFinalFS (src/render/native.cpp).
// Keeping the geometry and weighting formulas in a GL-free header lets unit tests
// verify resolution rounding, 16-bit distance packing, and edge-preserving upsampling.

inline int half_res_dim(int full_dim) {
    return full_dim > 1 ? (full_dim + 1) / 2 : 1;
}

struct PackedDistance {
    float g = 0.0f;  // high byte in [0, 1] (quantized to 1/255)
    float b = 0.0f;  // low byte in [0, 1] (quantized to 1/255)
};

inline PackedDistance pack_distance(float view_dist) {
    const float f = std::clamp(view_dist / 64.0f, 0.0f, 1.0f) * 255.0f;
    const float hi = std::floor(f);
    const float lo = std::floor((f - hi) * 255.0f + 0.5f);
    return {hi / 255.0f, std::clamp(lo / 255.0f, 0.0f, 1.0f)};
}

inline float unpack_distance(float g, float b) {
    return (g * 255.0f + b) * (64.0f / 255.0f);
}

struct AoSample {
    float ao = 1.0f;
    float dist = 0.0f;
};

// Joint bilateral 2x2 upsample matching sample_ao_bilateral() in kFinalFS.
// `fx`, `fy` are full-res integer pixel coordinates (corresponding to gl_FragCoord.xy - 0.5).
// `s00`, `s10`, `s01`, `s11` are the 4 half-res texels at (i0.x,i0.y), (i1.x,i0.y), (i0.x,i1.y), (i1.x,i1.y).
inline float bilateral_upsample_2x2(float fx, float fy, float d_full, int ao_w, int ao_h,
                                    AoSample s00, AoSample s10, AoSample s01, AoSample s11) {
    if (d_full > 60.0f) return 1.0f;
    const float ao_x = fx * 0.5f;
    const float ao_y = fy * 0.5f;
    const int i0x = std::clamp(int(std::floor(ao_x)), 0, std::max(0, ao_w - 1));
    const int i0y = std::clamp(int(std::floor(ao_y)), 0, std::max(0, ao_h - 1));
    const float frac_x = std::clamp(ao_x - float(i0x), 0.0f, 1.0f);
    const float frac_y = std::clamp(ao_y - float(i0y), 0.0f, 1.0f);
    const float inv_tol = 1.0f / (0.06f + 0.03f * d_full);
    auto depth_w = [&](float d_half) {
        const float dd = std::min(std::fabs(d_half - d_full) * inv_tol, 64.0f);
        return 1.0f / (1.0f + 16.0f * dd * dd);
    };
    const float w00 = (1.0f - frac_x) * (1.0f - frac_y) * depth_w(s00.dist);
    const float w10 = frac_x * (1.0f - frac_y) * depth_w(s10.dist);
    const float w01 = (1.0f - frac_x) * frac_y * depth_w(s01.dist);
    const float w11 = frac_x * frac_y * depth_w(s11.dist);
    const float wsum = w00 + w10 + w01 + w11;
    return wsum > 1e-12f ? (s00.ao * w00 + s10.ao * w10 + s01.ao * w01 + s11.ao * w11) / wsum : s00.ao;
}

}  // namespace render::ao_math
