// When something presses the Ripper's blade into the level. Kept apart from the game so that it can be tested.
#pragma once

#include <cmath>

namespace ripper_blade {

// An update moved the blade from `before` to `after`. The level stops the blade when its middle is `radius` away, so the middle
// comes closer only if something else pushed it there. `clear(a, b)`: nothing of the level is between them.
template <class Point, class Clear>
bool pressed_into_level(const Point& before, const Point& after, float radius, Clear&& clear) {
    constexpr float kPart = 0.9f;  // (the level itself leaves the blade at just about its radius)
    const float x = after.x - before.x, y = after.y - before.y, z = after.z - before.z;
    const float length = std::sqrt(x * x + y * y + z * z);
    if (!(length > 1e-5f) || !std::isfinite(length) || !(radius > 0)) return false;
    const float more = radius * kPart / length;
    return !clear(before, Point{after.x + x * more, after.y + y * more, after.z + z * more});
}

}  // namespace ripper_blade
