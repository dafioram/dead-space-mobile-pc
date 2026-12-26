#include "kinesis_hold_policy.h"

#include <iostream>
#include <stdexcept>

using kinesis_hold::HoldPolicy;

namespace {
void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}

// How long (ms) an object stays held at a frame time, or -1 if it is still held after `limit`.
int held_for(HoldPolicy& p, unsigned object, int dt, int limit, bool with_player) {
    for (int t = 0; t < limit; t += dt)
        if (!p.keep(object, dt, true, with_player)) return t + dt;
    return -1;
}

void test() {
    HoldPolicy p;
    require(held_for(p, 1, 16, 60000, true) == -1, "an object that follows is held for as long as the player likes");
    require(held_for(p, 1, 16, 900, false) == -1, "a corner that it has to get round does not drop it");
    require(p.keep(1, 16, true, true) && held_for(p, 1, 16, 900, false) == -1, "back again: the time starts over");
    p.reset();
    for (int dt : {4, 8, 16, 33, 50}) {
        p.reset();
        const int t = held_for(p, 1, dt, 5000, false);
        require(t >= HoldPolicy::kLeftBehindLimitMs && t < HoldPolicy::kLeftBehindLimitMs + dt + 1,
                "stuck behind a wall it is dropped after the same time at any frame rate");
    }

    p.reset();
    require(held_for(p, 1, 16, 900, false) == -1 && held_for(p, 2, 16, 900, false) == -1,
            "another object gets its own time");
    p.reset();
    require(!p.keep(1, 16, false, true), "an object out of range is let go of at once");
    p.reset();
    require(p.keep(1, 60000, true, false), "one very long frame does not drop it");
    require(p.keep(1, -5, true, false), "a negative step is harmless");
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
