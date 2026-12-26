// Which lights can reach which part of the picture. The final pass goes through the lights for every pixel, and most
// of them are far out of reach of most pixels: with a bit per light for each cell of a grid, it can pass over those
// without looking at them. No GL here. Only lights that cannot matter are left out, so the picture stays the same.
//
// Bits and not lists, because then all pixels still go through the same lights in the same order. GPUs work on groups of
// pixels, and desktop ones were slower with a list per cell than without any.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace render::light_grid {

constexpr int kColumns = 32, kRows = 18, kCells = kColumns * kRows;
constexpr int kMaxLights = 128;

struct Sphere {
    float x, y, z, radius;  // eye space: the camera looks along -z
};
struct Rect {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;  // cells, inclusive; empty if x1 < x0
};

// The cells a sphere can cover. `proj` is a column-major perspective projection.
inline Rect covered(const Sphere& s, const float* proj) {
    constexpr Rect all{0, 0, kColumns - 1, kRows - 1};
    // Something else than a plain perspective (never seen): no guesses.
    if (proj[3] != 0.0f || proj[7] != 0.0f || !(proj[11] < 0.0f) || proj[15] != 0.0f) return all;
    constexpr float kNear = 0.02f;  // nothing is drawn closer than this
    const float back = s.z - s.radius, front = std::min(s.z + s.radius, -kNear);
    if (!(back < -kNear)) return s.z == s.z ? Rect{} : all;  // behind the camera
    // The box around the sphere, cut off at the near side: what its corners span on the screen holds all of it.
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (int corner = 0; corner < 8; corner++) {
        const float x = s.x + (corner & 1 ? s.radius : -s.radius), y = s.y + (corner & 2 ? s.radius : -s.radius), z = corner & 4 ? front : back;
        const float w = proj[11] * z;
        const float sx = (proj[0] * x + proj[4] * y + proj[8] * z + proj[12]) / w, sy = (proj[1] * x + proj[5] * y + proj[9] * z + proj[13]) / w;
        lo[0] = std::min(lo[0], sx), hi[0] = std::max(hi[0], sx);
        lo[1] = std::min(lo[1], sy), hi[1] = std::max(hi[1], sy);
    }
    if (!(lo[0] <= hi[0]) || !(lo[1] <= hi[1])) return all;
    constexpr float kMargin = 0.004f;  // a few pixels, for rounding
    const auto cell = [](float v, int n) { return int(std::floor(std::clamp((v * 0.5f + 0.5f) * float(n), -1.0f, float(n)))); };
    Rect r{cell(lo[0] - kMargin, kColumns), cell(lo[1] - kMargin, kRows), cell(hi[0] + kMargin, kColumns), cell(hi[1] + kMargin, kRows)};
    r.x0 = std::max(r.x0, 0), r.y0 = std::max(r.y0, 0);
    r.x1 = std::min(r.x1, kColumns - 1), r.y1 = std::min(r.y1, kRows - 1);
    if (r.x1 < r.x0 || r.y1 < r.y0) return {};
    return r;
}

using Cell = std::array<std::uint32_t, kMaxLights / 32>;  // bit n of value n / 32: light n
using Grid = std::array<Cell, kCells>;                    // row by row from the bottom left

inline void build(const Sphere* lights, int count, const float* proj, Grid& grid) {
    grid.fill({});
    for (int i = 0; i < std::min(count, kMaxLights); i++) {
        const Rect r = covered(lights[i], proj);
        for (int y = r.y0; y <= r.y1; y++)
            for (int x = r.x0; x <= r.x1; x++) grid[std::size_t(y * kColumns + x)][std::size_t(i / 32)] |= 1u << (i % 32);
    }
}

}  // namespace render::light_grid
