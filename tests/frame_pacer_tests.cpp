#include "frame_pacer.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_vsync_policy() {
    using frame_pacer::PolicyInput;
    using frame_pacer::should_software_pace;

    // Unlimited, fast-forward, and turbo never software-pace.
    expect(!should_software_pace({0, 0, 60, false, false}), "unlimited off");
    expect(!should_software_pace({0, 1, 120, false, false}), "unlimited vsync");
    expect(!should_software_pace({60, 0, 60, true, false}), "fast-forward disables pacer");
    expect(!should_software_pace({60, 0, 60, false, true}), "turbo disables pacer");

    // VSync off: always software-pace when fps_limit > 0.
    expect(should_software_pace({60, 0, 60, false, false}), "vsync off 60@60");
    expect(should_software_pace({120, 0, 120, false, false}), "vsync off 120@120");
    expect(should_software_pace({144, 0, 60, false, false}), "vsync off 144@60");

    // VSync on + fps_limit >= refresh_hz: skip redundant software pacer to prevent beat spikes.
    expect(!should_software_pace({60, 1, 60, false, false}), "vsync on 60@60 skips software pacer");
    expect(!should_software_pace({120, 1, 120, false, false}), "vsync on 120@120 skips software pacer");
    expect(!should_software_pace({144, 1, 144, false, false}), "vsync on 144@144 skips software pacer");
    expect(!should_software_pace({144, 1, 120, false, false}), "vsync on 144@120 skips software pacer");
    expect(!should_software_pace({60, 1, 59, false, false}), "vsync on 60@59 (NTSC 59.94) skips software pacer");
    expect(!should_software_pace({120, 1, 119, false, false}), "vsync on 120@119 (NTSC 119.88) skips software pacer");
    expect(!should_software_pace({144, -1, 144, false, false}), "adaptive vsync 144@144 skips software pacer");

    // VSync on + fps_limit < refresh_hz: keep software pacer so user's lower cap is honored.
    expect(should_software_pace({60, 1, 120, false, false}), "vsync on 60@120 runs software pacer");
    expect(should_software_pace({60, 1, 144, false, false}), "vsync on 60@144 runs software pacer");
    expect(should_software_pace({120, 1, 144, false, false}), "vsync on 120@144 runs software pacer");
    expect(should_software_pace({30, 1, 60, false, false}), "vsync on 30@60 runs software pacer");

    // Unknown refresh rate: conservatively keep software pacer.
    expect(should_software_pace({60, 1, 0, false, false}), "unknown refresh keeps software pacer");
}

void test_exact_rational_accumulation() {
    constexpr uint64_t kFreq = 10000000ull;  // 10 MHz (Windows QPC)
    for (int fps : {60, 72, 90, 120, 144, 240}) {
        frame_pacer::SoftwarePacer pacer;
        uint64_t t = 1000000ull;
        const auto anchor = pacer.step(t, kFreq, fps);
        expect(!anchor.should_wait, "anchor frame does not stall");
        expect(anchor.target_tick == t, "anchor tick matches now");

        for (int i = 0; i < fps; ++i) {
            // Simulate a fast frame finishing 1 ms after previous target.
            t += kFreq / 1000ull;
            const auto plan = pacer.step(t, kFreq, fps);
            expect(plan.should_wait, "fast frame should wait");
            t = plan.target_tick;
        }
        expect(t == 1000000ull + kFreq, "exact 1-second accumulation with zero truncation drift");
    }
}

void test_sleep_margin_and_resync() {
    constexpr uint64_t kFreq = 10000000ull;
    frame_pacer::SoftwarePacer pacer;
    uint64_t t = 5000000ull;
    pacer.step(t, kFreq, 60);  // anchor

    // Fast frame (5 ms work at 60 FPS -> ~11.66 ms remaining -> sleep 9 ms with 2 ms spin margin).
    const auto plan1 = pacer.step(t + 50000ull, kFreq, 60, 2);
    expect(plan1.should_wait, "plan1 waits");
    expect(plan1.sleep_ms == 9u, "sleep reserves 2 ms spin margin");

    // Nearly done frame (15 ms work at 60 FPS -> ~1.66 ms remaining -> spin only, sleep_ms == 0).
    t = plan1.target_tick;
    const auto plan2 = pacer.step(t + 150000ull, kFreq, 60, 2);
    expect(plan2.should_wait, "plan2 waits");
    expect(plan2.sleep_ms == 0u, "short remaining wait skips coarse sleep");

    // Tiny overshoot (0.5 ms late < 1/4 frame = 4.16 ms): stays phase locked.
    t = plan2.target_tick;
    const uint64_t period = kFreq / 60ull;
    const auto tiny_late = pacer.step(t + period + 5000ull, kFreq, 60);
    expect(!tiny_late.should_wait, "tiny late does not wait");
    expect(tiny_late.target_tick <= t + period + 1ull, "tiny late keeps phase lock");

    // Large frame spike (10 ms late > 1/4 frame): resyncs to now so next frame gets a full period.
    const uint64_t spike_now = tiny_late.target_tick + period + 100000ull;
    const auto spike = pacer.step(spike_now, kFreq, 60);
    expect(!spike.should_wait, "spike does not wait");
    expect(spike.target_tick == spike_now, "large spike resyncs target to now");

    const auto recovery = pacer.step(spike_now + 40000ull, kFreq, 60);
    expect(recovery.should_wait, "recovery frame gets full period");
    expect(recovery.target_tick >= spike_now + period, "recovery frame does not rush early");

    // Changing fps_limit resets cleanly without waiting on old deadline.
    const auto switched = pacer.step(recovery.target_tick + 1000ull, kFreq, 120);
    expect(!switched.should_wait, "fps_limit switch re-anchors cleanly");
}

}  // namespace

int main() {
    test_vsync_policy();
    test_exact_rational_accumulation();
    test_sleep_margin_and_resync();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d test failure(s)\n", g_failures);
        return 1;
    }
    std::printf("frame_pacer_tests: all passed\n");
    return 0;
}
