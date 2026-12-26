// When a held Kinesis object is let go of. Kept apart from the game so that it can be tested.
#pragma once

#include <algorithm>

namespace kinesis_hold {

// The hold point is `length` from the player and a wall leaves only the part `reached` (0 to 1) of that clear. How far
// from the player an object that extends `half` towards the wall is held: clear of the wall, but not so close that it is
// inside the player; with no room for both, against the wall. Its middle is never pushed into the wall.
inline float stop_before_wall(float length, float reached, float half) {
    constexpr float kClosest = 0.6f, kGap = 0.05f;
    const float wall = length * reached;
    return std::max({wall - half, std::min(kClosest, wall - kGap), 0.0f});
}

class HoldPolicy {
public:
    static constexpr int kLeftBehindLimitMs = 1000;  // how long the object may be left behind
    static constexpr int kMaxStepMs = 100;           // a longer frame counts as this much
    static constexpr float kFollowStep = 0.5f;       // an object that gets this far (m) within the limit still follows

    // Where the held object is, seen from the player.
    enum class Place {
        with_player,  // where it is held, or the game itself would keep it
        away,         // in view, but further away than it is held: left behind unless it moves
        hidden,       // further away than it is held and behind a wall or a door: left behind
    };
    struct Point {
        float x = 0, y = 0, z = 0;
    };

    void reset() { *this = HoldPolicy{}; }

    // Once per game update while an object is held. True: keep holding it.
    bool keep(unsigned object, int dt_ms, bool in_range, Place place, const Point& at) {
        if (object != object_) object_ = object, left_ms_ = 0, from_ = at;
        if (!in_range) return false;
        const float dx = at.x - from_.x, dy = at.y - from_.y, dz = at.z - from_.z;
        const bool moved = dx * dx + dy * dy + dz * dz >= kFollowStep * kFollowStep;
        if (place == Place::with_player || moved) from_ = at;
        if (place == Place::with_player || (place == Place::away && moved)) left_ms_ = 0;
        else left_ms_ += std::clamp(dt_ms, 0, kMaxStepMs);
        return left_ms_ < kLeftBehindLimitMs;
    }

private:
    unsigned object_ = 0;
    int left_ms_ = 0;
    Point from_;  // where the object was when it last got on
};

}  // namespace kinesis_hold
