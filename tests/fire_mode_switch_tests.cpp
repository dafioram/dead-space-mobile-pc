// When the Line Gun is still switching its fire mode (fire_mode_switch_policy.h).
#include "fire_mode_switch_policy.h"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

void line_gun() {
    fire_mode_switch::LineGunSwitch s;
    constexpr std::uint32_t gun = 0x1000, other = 0x2000;
    require(!s.running(gun) && !s.running(0), "nothing at the start");
    s.animation(gun);
    require(!s.running(gun), "an animation alone, such as raising the gun, is no switch");
    s.alt_fire(gun), s.animation(gun);
    require(s.running(gun) && !s.running(other), "switching");
    s.animation(other);
    require(s.running(gun), "another gun's animation does not end it");
    s.alt_fire(gun), s.animation(gun);
    require(s.running(gun), "pressed again: it goes back, which is a switch too");
    s.animation(gun);
    require(!s.running(gun), "done with the animation after it");
    s.animation(gun);
    require(!s.running(gun), "and it stays so");
    s.alt_fire(gun), s.animation(gun), s.alt_fire(other), s.animation(other);
    require(!s.running(gun) && s.running(other), "a new gun after a load");
}

}  // namespace

int main() {
    try {
        line_gun();
        std::cout << "fire_mode_switch_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "fire_mode_switch_tests: " << e.what() << '\n';
        return 1;
    }
}
