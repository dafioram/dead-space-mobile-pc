#include "render/ao_math.h"

#include <cmath>
#include <cstdio>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_half_res_dims() {
    using render::ao_math::half_res_dim;
    expect(half_res_dim(3840) == 1920, "4K width halves to 1920");
    expect(half_res_dim(2160) == 1080, "4K height halves to 1080");
    expect(half_res_dim(1920) == 960, "1080p width halves to 960");
    expect(half_res_dim(1080) == 540, "1080p height halves to 540");
    expect(half_res_dim(1365) == 683, "odd width rounds up");
    expect(half_res_dim(767) == 384, "odd height rounds up");
    expect(half_res_dim(1) == 1, "1px clamps to 1");
    expect(half_res_dim(0) == 1, "0px clamps to 1");
}

void test_distance_pack_roundtrip() {
    using render::ao_math::pack_distance;
    using render::ao_math::unpack_distance;

    const float samples[] = {0.0f, 0.2f, 0.25098f, 0.5f, 1.0f, 2.75f, 8.125f, 16.0f, 31.99f, 59.5f, 64.0f};
    for (float d : samples) {
        const auto p = pack_distance(d);
        const float u = unpack_distance(p.g, p.b);
        expect(std::fabs(u - d) < 0.002f, "16-bit packed distance roundtrip within 2 mm");
    }
}

void test_bilateral_upsample() {
    using render::ao_math::AoSample;
    using render::ao_math::bilateral_upsample_2x2;

    // Even pixel (2*ax, 2*ay) lands exactly on s00.
    {
        const float v = bilateral_upsample_2x2(20.0f, 14.0f, 4.0f, 960, 540,
                                               {0.42f, 4.0f}, {0.95f, 4.0f}, {0.95f, 4.0f}, {0.95f, 4.0f});
        expect(std::fabs(v - 0.42f) < 1e-5f, "even full-res pixel reproduces exact half-res texel");
    }

    // Flat surface at odd-odd pixel blends all 4 equally (0.25 each).
    {
        const float v = bilateral_upsample_2x2(21.0f, 15.0f, 5.0f, 960, 540,
                                               {0.2f, 5.0f}, {0.4f, 5.0f}, {0.6f, 5.0f}, {0.8f, 5.0f});
        expect(std::fabs(v - 0.5f) < 1e-5f, "flat surface uses smooth bilinear blend");
    }

    // Silhouette edge: foreground (2.0 m, ao=0.9) next to background (10.0 m, ao=0.2).
    // A foreground full-res pixel must stay close to 0.9 with negligible background bleed.
    {
        const float fg = bilateral_upsample_2x2(21.0f, 14.0f, 2.0f, 960, 540,
                                                {0.9f, 2.0f}, {0.2f, 10.0f}, {0.9f, 2.0f}, {0.2f, 10.0f});
        expect(fg > 0.899f, "foreground silhouette pixel rejects background AO");

        const float bg = bilateral_upsample_2x2(21.0f, 14.0f, 10.0f, 960, 540,
                                                {0.9f, 2.0f}, {0.2f, 10.0f}, {0.9f, 2.0f}, {0.2f, 10.0f});
        expect(bg < 0.201f, "background silhouette pixel rejects foreground AO");
    }

    // Far-clip sky/background (> 60 m) returns 1.0 directly.
    {
        const float far = bilateral_upsample_2x2(21.0f, 15.0f, 65.0f, 960, 540,
                                                 {0.1f, 2.0f}, {0.1f, 2.0f}, {0.1f, 2.0f}, {0.1f, 2.0f});
        expect(far == 1.0f, "far-clip pixel returns unoccluded 1.0");
    }

    // Extreme depth mismatch (1px foreground wire at 0.2 m with all 4 samples at 60 m):
    // must remain finite and in [0, 1] without NaN/Inf.
    {
        const float wire = bilateral_upsample_2x2(21.0f, 15.0f, 0.2f, 960, 540,
                                                  {0.6f, 60.0f}, {0.6f, 60.0f}, {0.6f, 60.0f}, {0.6f, 60.0f});
        expect(std::isfinite(wire) && std::fabs(wire - 0.6f) < 1e-4f, "extreme mismatch stays finite");
    }
}

}  // namespace

int main() {
    test_half_res_dims();
    test_distance_pack_roundtrip();
    test_bilateral_upsample();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d test failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ao_math_tests: all passed\n");
    return 0;
}
