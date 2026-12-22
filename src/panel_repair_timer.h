// How long the current objective has pointed at a control panel that can no longer be used.
// Measured in real time, so the wait is the same at every frame rate.
#pragma once

#include <algorithm>
#include <cstdint>

namespace interact {

class PanelRepairTimer {
public:
    static constexpr std::uint32_t kWaitMs = 3000;
    // The check does not run in menus or scripted scenes. A longer gap between two checks counts as this
    // much, so that time spent there does not use up the wait.
    static constexpr std::uint32_t kMaxGapMs = 1000;

    // panel: the unusable panel, or 0 if there is none. True once the wait is over, which restarts it.
    bool update(std::uint32_t panel, std::uint32_t now_ms) {
        if (!panel || panel != panel_) {
            panel_ = panel;
            last_ms_ = now_ms;
            waited_ms_ = 0;
            return false;
        }
        waited_ms_ += std::min(now_ms - last_ms_, kMaxGapMs);  // (unsigned: right across a tick wraparound)
        last_ms_ = now_ms;
        if (waited_ms_ < kWaitMs) return false;
        panel_ = 0;
        return true;
    }

private:
    std::uint32_t panel_ = 0, last_ms_ = 0, waited_ms_ = 0;
};

}  // namespace interact
