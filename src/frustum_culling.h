#pragma once

#include <algorithm>
#include <cmath>

namespace frustum_culling {

// Pure widescreen frustum overscan and world-space plane padding helpers mirroring
// the guest PortalCulling / Frustum layout in libDeadSpace.so:
//   Frustum stores 6 Plane structs (20 bytes each: nx, ny, nz, w, d) with inward
//   unit normals where dot(n, p) + d >= 0 is inside:
//     0 (+0x00): Far
//     1 (+0x14): Near
//     2 (+0x28): Left
//     3 (+0x3c): Right
//     4 (+0x50): Top
//     5 (+0x64): Bottom

constexpr float kOverscanX = 0.22f;          // +22% per horizontal side (1.44x NDC half-width)
constexpr float kOverscanY = 0.12f;          // +12% per vertical side (1.24x NDC half-height)
constexpr float kMaxTanHalfAngle = 3.73205f; // tan(75 deg): keeps frustum strictly acute even at 32:9
constexpr float kNearPadMeters = 2.5f;
constexpr float kSidePadMeters = 2.5f;
constexpr float kVerticalPadMeters = 1.5f;

enum PlaneIndex : int {
    kFar = 0,
    kNear = 1,
    kLeft = 2,
    kRight = 3,
    kTop = 4,
    kBottom = 5,
    kPlaneCount = 6,
};

struct ScreenRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

struct FrustumPlane {
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 0.0f;
    float pad = 0.0f;
    float d = 0.0f;
};
static_assert(sizeof(FrustumPlane) == 20, "FrustumPlane must match guest 20-byte Plane layout");

// Expands the screen-space corner rect passed to Frustum::Frustum symmetrically so
// portals, side walls, and moving shadow casters stay visible near widescreen edges,
// while clamping the angular half-FOV strictly below 75 degrees.
inline ScreenRect expand_cull_rect(float x0, float y0, float x1, float y1, float aspect, float fov_y_deg) {
    const ScreenRect orig{x0, y0, x1, y1};
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !std::isfinite(aspect) || !std::isfinite(fov_y_deg))
        return orig;
    const float w = x1 - x0;
    const float h = y1 - y0;
    if (w <= 0.0f || h <= 0.0f || aspect <= 0.0f || fov_y_deg <= 1.0f || fov_y_deg >= 170.0f)
        return orig;

    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float tan_half_y = std::tan(fov_y_deg * 0.5f * kDegToRad);
    const float tan_half_x = tan_half_y * aspect;
    if (tan_half_y <= 1e-4f || tan_half_x <= 1e-4f) return orig;

    const float want_scale_x = 1.0f + 2.0f * kOverscanX;
    const float want_scale_y = 1.0f + 2.0f * kOverscanY;
    const float max_scale_x = kMaxTanHalfAngle / tan_half_x;
    const float max_scale_y = kMaxTanHalfAngle / tan_half_y;
    const float scale_x = std::max(1.0f, std::min(want_scale_x, max_scale_x));
    const float scale_y = std::max(1.0f, std::min(want_scale_y, max_scale_y));

    const float pad_x = (scale_x - 1.0f) * 0.5f * w;
    const float pad_y = (scale_y - 1.0f) * 0.5f * h;
    return {x0 - pad_x, y0 - pad_y, x1 + pad_x, y1 + pad_y};
}

// Shifts the near, left, right, top, and bottom frustum planes outward in world
// metres (leaving the far plane untouched). Each plane's normal must be finite and
// approximately unit-length before its offset is adjusted.
inline int pad_frustum_planes(FrustumPlane planes[kPlaneCount],
                              float near_pad = kNearPadMeters,
                              float side_pad = kSidePadMeters,
                              float vertical_pad = kVerticalPadMeters) {
    const float pads[kPlaneCount] = {0.0f, near_pad, side_pad, side_pad, vertical_pad, vertical_pad};
    int adjusted = 0;
    for (int i = 0; i < kPlaneCount; ++i) {
        if (pads[i] <= 0.0f) continue;
        FrustumPlane& p = planes[i];
        if (!std::isfinite(p.nx) || !std::isfinite(p.ny) || !std::isfinite(p.nz) || !std::isfinite(p.d)) continue;
        const float len2 = p.nx * p.nx + p.ny * p.ny + p.nz * p.nz;
        if (len2 < 0.90f || len2 > 1.10f) continue;
        p.d += pads[i];
        ++adjusted;
    }
    return adjusted;
}

inline bool point_in_aabb(const float p[3], const float lo[3], const float hi[3]) {
    for (int k = 0; k < 3; ++k) {
        if (!std::isfinite(p[k]) || !std::isfinite(lo[k]) || !std::isfinite(hi[k])) return false;
        if (p[k] < lo[k] || p[k] > hi[k]) return false;
    }
    return true;
}

// 06_titan_01 opens in a tram station whose tram side has no wall, so the corridor behind the station's exit
// door can be seen across the void. The closed door would hide it, but the box of env_island_02, the outdoor
// area reached later, is inflated to ~200 m by its sky and sandstorm nodes: it contains the station and
// overlaps the corridor, which links the two rooms permanently. While the player and the camera are on the
// station side and the door is fully closed, these corridor rooms are left out of the traversal.
namespace titan_station {

inline constexpr const char* kLevelId = "06_titan_01";
inline constexpr float kStationLo[3] = {-63.0f, -100.0f, 48.9f};
inline constexpr float kStationHi[3] = {-33.0f, -74.0f, 111.0f};
inline constexpr float kCorridorLo[3] = {-49.0f, -95.0f, 17.5f};
inline constexpr float kCorridorHi[3] = {-23.5f, -88.0f, 49.0f};
inline constexpr float kExitDoor[3] = {-35.9f, -92.5f, 48.6f};  // centre of the door's portal
inline constexpr float kExitDoorTolerance = 1.0f;

inline bool on_station_side(const float player[3], const float eye[3]) {
    return point_in_aabb(player, kStationLo, kStationHi) && point_in_aabb(eye, kStationLo, kStationHi);
}

// The room lies entirely within the stretch between the exit door and the slope up to the next level.
inline bool is_corridor_room(const float lo[3], const float hi[3]) {
    return point_in_aabb(lo, kCorridorLo, kCorridorHi) && point_in_aabb(hi, kCorridorLo, kCorridorHi);
}

inline bool is_exit_door(const float centre[3]) {
    for (int k = 0; k < 3; ++k)
        if (!(std::fabs(centre[k] - kExitDoor[k]) <= kExitDoorTolerance)) return false;
    return true;
}

}  // namespace titan_station

}  // namespace frustum_culling
