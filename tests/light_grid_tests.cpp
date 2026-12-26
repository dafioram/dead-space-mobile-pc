#include "render/light_grid.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed: %s (line %d)\n", #x, __LINE__); std::exit(1); } } while (0)
using namespace render::light_grid;

namespace {
void perspective(float m[16], float fx, float fy, float shift = 0) {
    for (int i = 0; i < 16; i++) m[i] = 0;
    m[0] = fx, m[5] = fy, m[8] = shift, m[10] = -1.01f, m[11] = -1, m[14] = -0.2f;
}
bool has(const Grid& g, int column, int row, int light) {  // as the shader reads it
    return (g[std::size_t(row * kColumns + column)][std::size_t(light / 32)] >> (light % 32)) & 1u;
}

// Whatever a light can reach has its bit there: random points inside random spheres, near and far, also around the camera.
void test_no_light_is_missed() {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-1, 1);
    static Grid g;
    long checked = 0, listed = 0, full = 0;
    for (int round = 0; round < 60; round++) {
        float m[16];
        perspective(m, 1.0f + 0.6f * u(rng), 1.9f + 0.6f * u(rng), 0.2f * u(rng));
        std::vector<Sphere> lights;
        for (int i = 0; i < 60; i++) lights.push_back({12 * u(rng), 6 * u(rng), -14.0f + 16 * u(rng), 1.9f + 1.7f * u(rng)});
        build(lights.data(), int(lights.size()), m, g);
        for (std::size_t i = 0; i < lights.size(); i++)
            for (int k = 0; k < 400; k++) {
                const float d[3] = {u(rng), u(rng), u(rng)}, r = lights[i].radius;
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] >= 1) continue;
                const float x = lights[i].x + d[0] * r, y = lights[i].y + d[1] * r, z = lights[i].z + d[2] * r;
                if (z > -0.03f) continue;
                const float sx = (m[0] * x + m[8] * z) / -z * 0.5f + 0.5f, sy = m[5] * y / -z * 0.5f + 0.5f;
                if (sx < 0 || sx >= 1 || sy < 0 || sy >= 1) continue;
                CHECK(has(g, int(sx * kColumns), int(sy * kRows), int(i)));
                checked++;
            }
        for (const Cell& c : g)
            for (std::uint32_t bits : c) listed += std::popcount(bits);
        full += long(lights.size()) * kCells;
    }
    CHECK(checked > 100000);
    CHECK(listed * 3 < full);  // and most of the work is gone
}
void test_edges() {
    float m[16];
    perspective(m, 1.0f, 1.8f);
    CHECK(covered({0, 0, 5, 2}, m).x1 < 0);                         // behind
    CHECK(covered({100, 0, -5, 2}, m).x1 < covered({100, 0, -5, 2}, m).x0);  // beside
    const Rect around = covered({0, 0, 0, 3}, m);                   // the camera is inside
    CHECK(around.x0 == 0 && around.y0 == 0 && around.x1 == kColumns - 1 && around.y1 == kRows - 1);
    CHECK(covered({0, 0, std::numeric_limits<float>::quiet_NaN(), 1}, m).x1 == kColumns - 1);
    m[15] = 1, m[11] = 0;                                           // not a perspective
    CHECK(covered({0, 0, -5, 1}, m).x1 == kColumns - 1);
}
void test_full() {
    float m[16];
    perspective(m, 1.0f, 1.8f);
    std::vector<Sphere> lights(200, Sphere{0, 0, 0, 5});  // more than fit; all around the camera
    static Grid g;
    build(lights.data(), int(lights.size()), m, g);
    for (const Cell& c : g)
        for (std::uint32_t bits : c) CHECK(bits == 0xffffffffu);
    build(nullptr, 0, m, g);
    for (const Cell& c : g)
        for (std::uint32_t bits : c) CHECK(bits == 0);
}
}  // namespace

int main() {
    test_no_light_is_missed();
    test_edges();
    test_full();
    std::puts("light_grid_tests passed");
}
