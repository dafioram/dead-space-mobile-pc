// The time each gun has to wait before it fires again. Kept apart from the game so that it can be tested.
#pragma once

#include <algorithm>
#include <array>

namespace weapon_cooldowns {

class Cooldowns {
public:
    // Slots of GameObjectPlayable's weapon index, with room for more guns. An index that is not a slot keeps the shared timer.
    static constexpr unsigned kSlots = 8;

    void reset() { *this = Cooldowns{}; }

    // The game has one timer, which it sets after a shot and counts down for the gun in hand. `timer` is its value and `gun` the
    // gun in hand, before the game's update takes `ms` off it (0: between two updates). Returns what the timer should be.
    //
    // If the gun was changed since the last call, the timer is still that of the gun before. Every other gun is counted down
    // here by the same steps as the game uses, so each has waited exactly its own time, in hand or not.
    int step(unsigned gun, int timer, int ms) {
        if (!known_) gun_ = gun, known_ = true;
        if (gun != gun_) {
            if (gun_ < kSlots) left_[gun_] = std::max(timer, 0);
            if (gun < kSlots) timer = left_[gun];
            gun_ = gun;
        }
        for (unsigned i = 0; i < kSlots; ++i)
            if (i != gun_) left_[i] = std::max(left_[i] - std::max(ms, 0), 0);
        return timer;
    }

private:
    std::array<int, kSlots> left_{};  // milliseconds; not used for the gun in hand
    unsigned gun_ = 0;
    bool known_ = false;
};

}  // namespace weapon_cooldowns
