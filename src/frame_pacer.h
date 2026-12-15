#pragma once

#include <cstdint>

namespace frame_pacer {

struct PolicyInput {
    int fps_limit = 0;      // 0 = unlimited
    int swap_interval = 0;  // SDL_GL_GetSwapInterval(): 0 = VSync off, non-zero = VSync on
    int refresh_hz = 0;     // active display refresh rate in Hz (<= 0 if unknown)
    bool fast_forward = false;
    bool turbo = false;
};

// Returns true when software frame pacing should run for the current frame.
// When VSync is active on a display whose refresh rate is known and does not
// exceed the requested FPS limit (including NTSC-truncated rates such as 59 Hz
// with a 60 FPS cap or 119 Hz with a 120 FPS cap), VSync already paces frames.
// Running a second software timer at the same or higher rate causes beat-frequency
// missed VBlanks and periodic frametime spikes.
inline bool should_software_pace(const PolicyInput& in) {
    if (in.fps_limit <= 0 || in.fast_forward || in.turbo) return false;
    if (in.swap_interval != 0 && in.refresh_hz > 0 && in.fps_limit >= in.refresh_hz) return false;
    return true;
}

// Software frame-interval pacer using exact rational remainder accumulation
// (zero truncation drift at 120/144/240 FPS), clean reset across mode changes,
// a coarse-sleep spin margin to avoid OS timer overshoot, and immediate resync
// after large frame spikes so recovery frames do not rush early.
struct SoftwarePacer {
    uint64_t next_tick = 0;
    uint64_t rem = 0;  // fractional remainder in [0, fps_limit)
    int last_fps_limit = 0;
    bool active = false;

    void reset() {
        next_tick = 0;
        rem = 0;
        last_fps_limit = 0;
        active = false;
    }

    struct WaitPlan {
        uint64_t target_tick = 0;
        uint32_t sleep_ms = 0;  // coarse sleep before fine spin-wait
        bool should_wait = false;
    };

    WaitPlan step(uint64_t now, uint64_t freq, int fps_limit, uint32_t spin_margin_ms = 2) {
        if (fps_limit <= 0 || freq == 0) {
            reset();
            return {};
        }
        // First active frame after startup, resume, or FPS-limit change: anchor
        // to `now` without stalling an extra full frame period.
        if (!active || last_fps_limit != fps_limit) {
            active = true;
            last_fps_limit = fps_limit;
            next_tick = now;
            rem = 0;
            return {now, 0, false};
        }
        const uint64_t limit = uint64_t(fps_limit);
        const uint64_t base_period = freq / limit;
        const uint64_t period_rem = freq % limit;
        next_tick += base_period;
        rem += period_rem;
        if (rem >= limit) {
            next_tick += 1;
            rem -= limit;
        }
        if (now < next_tick) {
            const uint64_t remaining_ticks = next_tick - now;
            const uint64_t remaining_ms =
                (remaining_ticks / freq) * 1000ull + ((remaining_ticks % freq) * 1000ull) / freq;
            const uint32_t sleep_ms =
                remaining_ms > spin_margin_ms ? uint32_t(remaining_ms - spin_margin_ms) : 0u;
            return {next_tick, sleep_ms, true};
        }
        // Keep phase lock across tiny (< 1/4 frame) spin/wakeup overshoots so
        // steady-state FPS stays exact, but resync larger spikes immediately so
        // the next frame gets a full interval instead of a short catch-up burst.
        const uint64_t late_ticks = now - next_tick;
        if (late_ticks > base_period / 4) {
            next_tick = now;
            rem = 0;
        }
        return {next_tick, 0, false};
    }
};

}  // namespace frame_pacer
