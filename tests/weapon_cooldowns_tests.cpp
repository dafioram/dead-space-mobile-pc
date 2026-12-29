// Each gun waits its own time (weapon_cooldowns_policy.h).
#include "weapon_cooldowns_policy.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using weapon_cooldowns::Cooldowns;

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

enum Gun : unsigned { kCutter, kRipper, kLineGun, kCorer, kStasis, kNone, kRifle };  // kRifle: a slot the game does not use yet
constexpr int kStep = 16;

// The game's side of it: one timer, set by a shot and counted down in every update
struct Game {
    Cooldowns cooldowns;
    unsigned gun = kCutter;
    int timer = 0;

    bool fire(int cooldown) {
        timer = cooldowns.step(gun, timer, 0);
        if (timer != 0) return false;
        timer = cooldown;
        return true;
    }
    // `next`: the gun is changed during the update, before or after the game counts down
    void update(int ms, int next = -1, bool before = false) {
        timer = cooldowns.step(gun, timer, ms);
        if (next >= 0 && before) gun = unsigned(next);
        timer = std::max(timer - ms, 0);
        if (next >= 0 && !before) gun = unsigned(next);
    }
    void run(int ms) {
        for (; ms > 0; ms -= kStep) update(kStep);
    }
};

void other_guns_are_free() {
    for (const unsigned other : {kCutter, kRipper, kLineGun, kRifle}) {
        Game g;
        g.gun = kCorer;
        require(g.fire(5000), "the Corer should fire");
        require(!g.fire(5000), "the Corer fired twice");
        g.update(kStep, int(other));
        require(g.fire(500), "another gun had to wait for the Corer");
        g.update(kStep, kCorer);
        require(!g.fire(5000), "changing guns let the Corer fire early");
    }
}

// Counted in updates, a gun waits as long as if it had stayed in hand: never shorter, and not longer either.
void put_away_guns_cool_down() {
    for (const unsigned gun : {kLineGun, kCorer, kRifle})
        for (const bool before : {false, true})
            for (const int away : {1, 3, 60, 124, 125, 126, 400}) {
                constexpr int kWait = 2000;
                Game g;
                g.gun = gun;
                require(g.fire(kWait), "the first shot");
                int updates = 0;
                const auto update = [&](int next = -1) { g.update(kStep, next, before), ++updates; };
                update(kCutter);
                for (int i = 0; i < away; ++i) {
                    if (i % 40 == 0) g.fire(500);  // the other gun is used meanwhile
                    update();
                }
                update(int(gun));
                while (!g.fire(kWait)) {
                    require(updates * kStep < kWait, "a gun that was put away waited too long");
                    update();
                }
                require(updates * kStep >= kWait, "a gun that was put away was ready too early");
            }
}

void several_at_once() {
    Game g;
    g.gun = kCorer;
    g.fire(5000);
    g.update(kStep, kLineGun);
    require(g.fire(2000), "Line Gun");
    g.update(kStep, kRifle);
    require(g.fire(300), "a gun in a slot of its own");
    g.update(kStep, kLineGun);
    require(!g.fire(2000), "the Line Gun was still cooling down");
    g.update(kStep, kNone);
    g.run(2000);
    g.update(kStep, kLineGun);
    require(g.fire(2000), "the Line Gun should be ready");
    g.update(kStep, kCorer);
    require(!g.fire(5000), "the Corer was still cooling down");
    g.run(3000);
    require(g.fire(5000), "the Corer should be ready");
}

void edges() {
    Game g;
    g.gun = kCorer;
    g.fire(5000);
    for (int i = 0; i < 100; ++i) g.update(0);  // the game stands still
    g.update(0, kCutter);
    g.update(0, kCorer);
    require(g.timer == 5000 || g.cooldowns.step(g.gun, g.timer, 0) == 5000, "time passed while the game stood still");
    g.cooldowns.reset(), g.timer = 0;
    require(g.fire(5000), "a new player starts ready");

    // One gun alone: the timer is never touched.
    Cooldowns alone;
    for (const int t : {500, 484, 0, 5000, 1}) require(alone.step(kCutter, t, kStep) == t, "the gun in hand is left to the game");
    // An index that is not a slot
    Cooldowns odd;
    odd.step(kCorer, 5000, kStep);
    require(odd.step(77, 4984, kStep) == 4984, "an unknown gun keeps the shared timer");
    require(odd.step(kCorer, 4968, kStep) == 4968, "the time of a known gun was lost");
    require(odd.step(kCutter, -5, -7) == 0, "impossible times");
}

}  // namespace

int main() {
    try {
        other_guns_are_free();
        put_away_guns_cool_down();
        several_at_once();
        edges();
        std::cout << "weapon_cooldowns_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "weapon_cooldowns_tests: " << e.what() << '\n';
        return 1;
    }
}
