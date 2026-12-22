#include "frustum_culling.h"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_expand_cull_rect() {
    using frustum_culling::expand_cull_rect;

    // 16:9 @ 50 deg vertical FOV: full +22% horizontal / +12% vertical overscan.
    {
        const auto r = expand_cull_rect(0.0f, 0.0f, 1920.0f, 1080.0f, 16.0f / 9.0f, 50.0f);
        const float expected_pad_x = 1920.0f * frustum_culling::kOverscanX;
        const float expected_pad_y = 1080.0f * frustum_culling::kOverscanY;
        expect(std::fabs(r.x0 - (-expected_pad_x)) < 1e-3f, "16:9 x0 expanded by -22%");
        expect(std::fabs(r.x1 - (1920.0f + expected_pad_x)) < 1e-3f, "16:9 x1 expanded by +22%");
        expect(std::fabs(r.y0 - (-expected_pad_y)) < 1e-3f, "16:9 y0 expanded by -12%");
        expect(std::fabs(r.y1 - (1080.0f + expected_pad_y)) < 1e-3f, "16:9 y1 expanded by +12%");
    }

    // 21:9 ultrawide @ 50 deg FOV: also receives full overscan safely.
    {
        const auto r = expand_cull_rect(0.0f, 0.0f, 2560.0f, 1080.0f, 2560.0f / 1080.0f, 50.0f);
        expect(r.x0 < -500.0f && r.x1 > 3060.0f, "21:9 receives wide horizontal overscan");
    }

    // Extreme 32:9 super-ultrawide @ 75 deg vertical FOV: clamps below 75 deg half-angle,
    // never flips or shrinks below original viewport.
    {
        const float aspect = 32.0f / 9.0f;
        const float fov_y = 75.0f;
        const auto r = expand_cull_rect(0.0f, 0.0f, 5120.0f, 1440.0f, aspect, fov_y);
        expect(r.x0 <= 0.0f && r.x1 >= 5120.0f, "32:9 wide FOV never shrinks horizontal rect");
        const float scale_x = (r.x1 - r.x0) / 5120.0f;
        const float tan_half_x = scale_x * aspect * std::tan(fov_y * 0.5f * 3.14159265f / 180.0f);
        expect(tan_half_x <= frustum_culling::kMaxTanHalfAngle + 1e-3f, "32:9 wide FOV clamps half-angle <= 75 deg");
    }

    // Degenerate / NaN inputs return original rect unchanged.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto r1 = expand_cull_rect(0.0f, 0.0f, 0.0f, 1080.0f, 1.77f, 50.0f);
        expect(r1.x0 == 0.0f && r1.x1 == 0.0f, "zero-width rect untouched");
        const auto r2 = expand_cull_rect(0.0f, 0.0f, 1920.0f, 1080.0f, nan, 50.0f);
        expect(r2.x0 == 0.0f && r2.x1 == 1920.0f, "NaN aspect returns original rect");
    }
}

void test_pad_frustum_planes() {
    using namespace frustum_culling;
    FrustumPlane planes[kPlaneCount] = {
        {0.0f, 0.0f, 1.0f, 0.0f, 300.0f},   // Far
        {0.0f, 0.0f, -1.0f, 0.0f, -0.2f},   // Near
        {1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // Left
        {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f},    // Right
        {0.0f, -1.0f, 0.0f, 0.0f, 0.0f},    // Top
        {0.0f, 1.0f, 0.0f, 0.0f, 0.0f},     // Bottom
    };
    const int n = pad_frustum_planes(planes);
    expect(n == 5, "5 planes (Near/Left/Right/Top/Bottom) adjusted");
    expect(planes[kFar].d == 300.0f, "Far plane left untouched");
    expect(std::fabs(planes[kNear].d - (-0.2f + kNearPadMeters)) < 1e-5f, "Near plane padded outward");
    expect(std::fabs(planes[kLeft].d - kSidePadMeters) < 1e-5f, "Left plane padded outward");
    expect(std::fabs(planes[kRight].d - kSidePadMeters) < 1e-5f, "Right plane padded outward");
    expect(std::fabs(planes[kTop].d - kVerticalPadMeters) < 1e-5f, "Top plane padded outward");
    expect(std::fabs(planes[kBottom].d - kVerticalPadMeters) < 1e-5f, "Bottom plane padded outward");

    // Non-unit / zero normal planes are safely skipped.
    FrustumPlane bad[kPlaneCount] = {};
    bad[kLeft] = {2.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    expect(pad_frustum_planes(bad) == 0, "degenerate normals are not modified");
    expect(bad[kLeft].d == 1.0f, "non-unit plane d preserved");
}

void test_point_in_aabb() {
    using frustum_culling::point_in_aabb;
    const float lo[3] = {-5.0f, 0.0f, -10.0f};
    const float hi[3] = {5.0f, 4.0f, 10.0f};
    const float inside[3] = {0.0f, 2.0f, 0.0f};
    const float edge[3] = {5.0f, 0.0f, -10.0f};
    const float outside[3] = {5.1f, 2.0f, 0.0f};
    const float bad[3] = {std::numeric_limits<float>::quiet_NaN(), 2.0f, 0.0f};
    expect(point_in_aabb(inside, lo, hi), "interior point inside AABB");
    expect(point_in_aabb(edge, lo, hi), "boundary point inside AABB");
    expect(!point_in_aabb(outside, lo, hi), "exterior point outside AABB");
    expect(!point_in_aabb(bad, lo, hi), "NaN point rejected");
}

}  // namespace

int main() {
    {
        // Boxes as built by the game in 06_titan_01
        namespace ts = frustum_culling::titan_station;
        const float ramp[3] = {-47.4f, -93.0f, 60.0f}, ramp_eye[3] = {-48.8f, -91.9f, 60.9f};
        const float corridor[3] = {-36.0f, -93.0f, 43.0f}, corridor_eye[3] = {-36.0f, -91.9f, 40.5f};
        expect(ts::on_station_side(ramp, ramp_eye), "tram ramp is on the station side");
        expect(!ts::on_station_side(corridor, corridor_eye), "corridor is not on the station side");
        expect(!ts::on_station_side(corridor, ramp_eye), "player beyond the door is not on the station side");
        expect(!ts::on_station_side(ramp, corridor_eye), "camera beyond the door is not on the station side");
        const float rooms[][6] = {{-38.1f, -94.0f, 38.0f, -33.9f, -91.3f, 48.6f}, {-41.0f, -94.0f, 30.9f, -31.0f, -91.3f, 38.0f},
                                  {-48.2f, -94.0f, 28.0f, -41.0f, -91.3f, 35.1f}, {-31.0f, -94.0f, 28.0f, -23.9f, -91.3f, 38.0f},
                                  {-33.5f, -94.0f, 30.7f, -27.0f, -91.4f, 35.3f}, {-48.1f, -94.0f, 18.0f, -43.9f, -88.3f, 28.0f}};
        for (const auto& r : rooms) expect(ts::is_corridor_room(r, r + 3), "corridor room is recognised");
        const float station[6] = {-62.8f, -102.7f, 48.9f, -33.1f, -74.7f, 110.9f};
        const float island[6] = {-141.4f, -129.1f, -74.6f, 61.0f, -92.1f, 62.9f};
        expect(!ts::is_corridor_room(station, station + 3), "the station is never hidden");
        expect(!ts::is_corridor_room(island, island + 3), "the outdoor area is never hidden");
        const float door[3] = {-35.9f, -92.5f, 48.6f}, other[3] = {-36.0f, -92.6f, 38.0f};
        expect(ts::is_exit_door(door) && !ts::is_exit_door(other), "only the exit door's portal is matched");
    }
    test_expand_cull_rect();
    test_pad_frustum_planes();
    test_point_in_aabb();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d test failure(s)\n", g_failures);
        return 1;
    }
    std::printf("frustum_culling_tests: all passed\n");
    return 0;
}
