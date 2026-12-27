// When and how far the player is raised over a step or onto a slope (floor_step_policy.h).
#include "floor_step_policy.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

using floor_step::Found;
using floor_step::Raise;

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

constexpr float kBody = 0.45f, kMiddle = 1.0f;  // the player's radius, and how high the middle of the body is

// What a sphere lowered over the player's middle comes to rest on, worked out exactly. `ahead` is how far away the step or
// the slope is; negative when the middle is past it.
Found over_step(float radius, float ahead, float height) {
    const float floor = ahead <= 0 ? height : 0;  // the ray's floor: everything is measured from it
    float centre = floor + radius, up = 1;
    const float edge = std::fabs(ahead);
    if (edge < radius && height + std::sqrt(radius * radius - edge * edge) > centre) {
        centre = height + std::sqrt(radius * radius - edge * edge);
        up = (centre - height) / radius;
    }
    return {true, floor + kMiddle - centre, up};
}
Found over_slope(float radius, float ahead, float degrees) {
    const float a = degrees * 3.14159265f / 180, centre = (radius - ahead * std::sin(a)) / std::cos(a);
    return centre > radius ? Found{true, kMiddle - centre, std::cos(a)} : Found{true, kMiddle - radius, 1};
}
// As floor_step.cpp asks: the widest probe that does not touch a wall.
template <class Probe>
float raised(Probe probe) {
    for (const float grow : floor_step::kProbeGrow) {
        const Raise r = floor_step::raise(probe(kBody + grow), kBody + grow, kMiddle);
        if (!r.wall) return r.height;
    }
    return 0;
}
// How far the body itself has to be raised to touch nothing.
template <class Probe>
float needed(Probe probe) { return std::max(0.0f, kMiddle - kBody - probe(kBody).travel); }

// If the body is clear of the floor wherever it is, nothing pushes it back, however small the steps it moves in.
void test_never_held_up() {
    for (const float height : {0.02f, 0.05f, 0.14f, 0.17f, 0.25f, 0.30f}) {
        float before = 0;
        for (float ahead = 0.6f; ahead > 0; ahead -= 0.002f) {
            const auto probe = [&](float radius) { return over_step(radius, ahead, height); };
            const float r = raised(probe);
            require(r >= needed(probe) - 0.0011f, "the body is raised before a step of " + std::to_string(height) + " m stops it");
            require(r <= height + 0.001f, "and never higher than the step");
            require(r >= before - 0.0011f, "and not lowered again while walking on");
            before = r;
        }
        require(before > height * 0.9f, "when the middle gets to the step, the body is already on it");
    }
    for (const float degrees : {5.0f, 17.0f, 31.0f, 45.0f})
        for (float ahead = 0.6f; ahead >= 0; ahead -= 0.002f) {
            const auto probe = [&](float radius) { return over_slope(radius, ahead, degrees); };
            require(raised(probe) >= needed(probe) - 0.0011f, "the same where a slope begins");
        }
}

void test_walking_down() {
    for (const float height : {0.05f, 0.17f}) {
        require(raised([&](float radius) { return over_step(radius, -0.2f, height); }) == 0, "on top of a step nothing changes");
        // past the edge, over the lower floor: down in one movement instead of a drop
        float before = height + 1;
        for (float past = 0.001f; past < 0.6f; past += 0.002f) {
            const float r = raised([&](float radius) { return over_step(radius, past, height); });
            require(r <= before + 0.0011f, "walking down a step lowers the body bit by bit");
            before = r;
        }
        require(before == 0, "all the way");
    }
}

void test_too_high() {
    for (const float height : {0.40f, 0.44f, 0.6f, 0.9f})
        for (float ahead = 0.6f; ahead > 0; ahead -= 0.002f) {
            const float r = raised([&](float radius) { return over_step(radius, ahead, height); });
            require(r == 0, "a ledge of " + std::to_string(height) + " m is not climbed");
        }
    require(raised([](float radius) { return over_step(radius, 0.001f, 1.5f); }) == 0, "a drop stays a drop");
}

void test_walls() {
    // Beside a wall the widest probe touches it at once. The next one fits and still finds the step ahead.
    const auto beside_wall = [](float radius) { return radius > 0.45f ? Found{true, 0.0f, 0.0f} : over_step(radius, 0.1f, 0.14f); };
    require(raised(beside_wall) > 0.12f, "a step is walked over along a wall too");
    require(raised([](float) { return Found{true, 0.0f, 0.0f}; }) == 0, "in a corner nothing is done");
    require(floor_step::raise({true, 0.3f, 0.05f}, kBody, kMiddle).wall, "a surface that is touched too high up is a wall");
}

void test_level_ground_and_bad_values() {
    for (const float grow : floor_step::kProbeGrow) {
        const float radius = kBody + grow;
        const Raise r = floor_step::raise({true, kMiddle - radius, 1}, radius, kMiddle);
        require(!r.wall && r.height == 0, "on level ground the body stays where the game put it");
        require(floor_step::raise({true, kMiddle - radius + 0.3f, 1}, radius, kMiddle).height == 0, "it is never lowered");
    }
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(floor_step::raise({}, kBody, kMiddle).height == 0, "nothing found, nothing done");
    require(floor_step::raise({true, nan, 1}, kBody, kMiddle).height == 0 && floor_step::raise({true, 0.4f, 1}, kBody, nan).height == 0 &&
                floor_step::raise({true, 0.4f, 1}, 0, kMiddle).height == 0 && floor_step::raise({true, 0.4f, nan}, kBody, kMiddle).height == 0,
            "nor with values that make no sense");
    require(raised([](float radius) { return over_slope(radius, -0.0f, 17); }) < 0.025f, "on the game's ramps the feet stay within 2.5 cm of the ground");
}

}  // namespace

int main() {
    try {
        test_never_held_up();
        test_walking_down();
        test_too_high();
        test_walls();
        test_level_ground_and_bad_values();
        std::cout << "floor_step_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
