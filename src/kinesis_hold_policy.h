// When a held Kinesis object is let go of. Kept apart from the game so that it can be tested.
#pragma once

#include <algorithm>

namespace kinesis_hold {

class HoldPolicy {
public:
    static constexpr int kLeftBehindLimitMs = 1000;  // how long the object may be stuck behind a wall or a door
    static constexpr int kMaxStepMs = 100;       // a longer frame counts as this much

    void reset() { *this = HoldPolicy{}; }

    // Once per game update while an object is held. True: keep holding it. `with_player` is false while something hides
    // the object and it is further away than it is held.
    bool keep(unsigned object, int dt_ms, bool in_range, bool with_player) {
        if (object != object_) object_ = object, left_ms_ = 0;
        if (!in_range) return false;
        left_ms_ = with_player ? 0 : left_ms_ + std::clamp(dt_ms, 0, kMaxStepMs);
        return left_ms_ < kLeftBehindLimitMs;
    }

private:
    unsigned object_ = 0;
    int left_ms_ = 0;
};

}  // namespace kinesis_hold
