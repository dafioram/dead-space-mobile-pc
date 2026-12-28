// The Ripper's blade under a body that presses it down (ripper_blade_policy.h).
#include "ripper_blade_policy.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

struct Point {
    float x = 0, y = 0, z = 0;
};

constexpr float kRadius = 0.2f;  // the blade's

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

// A floor at height 0, seen from both sides
bool floor_clear(const Point& a, const Point& b) { return (a.y > 0) == (b.y > 0); }

// One update as the game does it: a body pushes the blade down and hides the floor from it. Otherwise the floor stops it, on
// the side its middle is on. It is aimed at the floor.
Point game_update(Point at, float push) {
    if (push > 0) return {at.x, at.y - push, at.z};
    return {at.x, at.y > 0 ? std::max(at.y - 0.05f, kRadius) : std::min(at.y + 0.05f, -kRadius), at.z};
}

void under_a_body() {
    for (const float push : {0.005f, 0.01f, 0.04f, 0.1f, 0.3f}) {
        Point original{1, 0.5f, 2}, fixed = original;
        for (int i = 0; i < 200; ++i) {
            original = game_update(original, push);
            Point next = game_update(fixed, push);
            if (ripper_blade::pressed_into_level(fixed, next, kRadius, floor_clear)) next = game_update(fixed, 0);
            fixed = next;
            require(fixed.y > 0.85f * kRadius, "a body pushed the blade into the floor");
        }
        require(original.y < 0, "the original's blade should be below the floor");
    }
}

void everything_else() {
    using ripper_blade::pressed_into_level;
    int asked = 0;
    const auto clear = [&](const Point&, const Point&) { return ++asked, true; };
    const Point a{1, 2, 3}, b{1.5f, 1, 3};
    require(!pressed_into_level(a, b, kRadius, clear) && asked == 1, "a free path was not followed");
    require(!pressed_into_level(a, a, kRadius, clear) && asked == 1, "a blade at rest needs no check");
    require(pressed_into_level(a, b, kRadius, [](const Point&, const Point&) { return false; }), "a wall was passed");
    // The level alone stops the blade at its radius, however it gets there.
    require(!pressed_into_level(Point{0, 1, 0}, Point{0, kRadius, 0}, kRadius, floor_clear) && !pressed_into_level(Point{0, 1, 0}, Point{2, kRadius, 0}, kRadius, floor_clear),
            "a blade that the floor stops is not pressed");
    require(pressed_into_level(Point{0, 1, 0}, Point{0, kRadius / 2, 0}, kRadius, floor_clear), "a blade that is partly in the floor is pressed");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(!pressed_into_level(a, Point{nan, 1, 1}, kRadius, clear) && !pressed_into_level(a, b, nan, clear) && !pressed_into_level(a, b, 0, clear) && asked == 1,
            "impossible values were used");
}

}  // namespace

int main() {
    try {
        under_a_body();
        everything_else();
        std::cout << "ripper_blade_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ripper_blade_tests: " << e.what() << '\n';
        return 1;
    }
}
