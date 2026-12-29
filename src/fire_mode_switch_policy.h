// Whether the Line Gun is still switching its fire mode (fire_mode_switch.h).
#pragma once

#include <cstdint>

namespace fire_mode_switch {

// The gun itself has no such state: it counts as idle at once. The switch lasts for the animation that it starts, that is
// until the next one, whatever that is: the idle one after it, being lowered, a reload.
class LineGunSwitch {
public:
    void alt_fire(std::uint32_t gun) { gun_ = gun, animated_ = false; }  // accepted; it starts the animation right after
    void animation(std::uint32_t gun) {
        if (gun != gun_) return;
        if (animated_) gun_ = 0;
        animated_ = true;
    }
    bool running(std::uint32_t gun) const { return gun && gun == gun_; }

private:
    std::uint32_t gun_ = 0;
    bool animated_ = false;
};

}  // namespace fire_mode_switch
