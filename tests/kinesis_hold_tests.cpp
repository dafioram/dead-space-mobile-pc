#include "kinesis_hold_policy.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using kinesis_hold::HoldPolicy;
using Place = HoldPolicy::Place;

namespace {
void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}

// How long (ms) an object that moves at `speed` (m/s) stays held at a frame time, or -1 if it is still held after `limit`.
int held_for(HoldPolicy& p, unsigned object, int dt, int limit, Place place, float speed = 0) {
    for (int t = 0; t < limit; t += dt)
        if (!p.keep(object, dt, true, place, {5, 1, speed * float(t) / 1000})) return t + dt;
    return -1;
}

void test() {
    HoldPolicy p;
    require(held_for(p, 1, 16, 60000, Place::with_player) == -1, "an object that follows is held for as long as the player likes");
    require(held_for(p, 1, 16, 900, Place::hidden) == -1, "a corner that it has to get round does not drop it");
    require(p.keep(1, 16, true, Place::with_player, {}) && held_for(p, 1, 16, 900, Place::hidden) == -1, "back again: the time starts over");
    p.reset();
    for (int dt : {4, 8, 16, 33, 50}) {
        for (Place place : {Place::hidden, Place::away}) {
            p.reset();
            const int t = held_for(p, 1, dt, 5000, place);
            require(t >= HoldPolicy::kLeftBehindLimitMs && t < HoldPolicy::kLeftBehindLimitMs + dt + 1,
                    "stuck behind a wall or caught on something it is dropped after the same time at any frame rate");
        }
        p.reset();
        require(held_for(p, 1, dt, 5000, Place::hidden, 3) > 0, "moving about behind a wall does not keep it");
        p.reset();
        require(held_for(p, 1, dt, 20000, Place::away, 1) == -1, "an object in view that still follows is held");
        p.reset();
        require(held_for(p, 1, dt, 5000, Place::away, 0.1f) > 0, "one that hardly moves is caught on something");
    }
    p.reset();
    require(held_for(p, 1, 16, 900, Place::away) == -1 && p.keep(1, 16, true, Place::with_player, {}) &&
                held_for(p, 1, 16, 900, Place::away) == -1,
            "caught for a moment only: the time starts over");

    p.reset();
    require(held_for(p, 1, 16, 900, Place::hidden) == -1 && held_for(p, 2, 16, 900, Place::hidden) == -1,
            "another object gets its own time");
    p.reset();
    require(!p.keep(1, 16, false, Place::with_player, {}), "an object out of range is let go of at once");
    p.reset();
    require(p.keep(1, 60000, true, Place::hidden, {}), "one very long frame does not drop it");
    require(p.keep(1, -5, true, Place::hidden, {}), "a negative step is harmless");

    using kinesis_hold::stop_before_wall;
    require(std::fabs(stop_before_wall(2, 0.75f, 0.5f) - 1) < 0.001f, "it stops clear of a wall 1.5 m away");
    require(std::fabs(stop_before_wall(2, 0.4f, 0.5f) - 0.6f) < 0.001f, "near a wall it stays in front of the player");
    for (float wall = 0; wall <= 1; wall += 0.01f)
        for (float half : {0.1f, 0.3f, 0.9f}) {
            const float at = stop_before_wall(2, wall, half);
            require(at >= 0 && at <= std::max(2 * wall - 0.049f, 0.0f), "its middle never gets to the wall, or behind the player");
        }
}
}  // namespace

int main() {
    try {
        test();
        std::cout << "Kinesis hold tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
