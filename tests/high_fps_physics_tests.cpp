#include "high_fps_physics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {

void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

bool near(float a, float b, float eps = 1e-6f) {
    return std::fabs(a - b) <= eps;
}

// What btDiscreteDynamicsWorld::stepSimulation does with its arguments: returns the time it simulates.
float simulate(const high_fps_physics::BulletStepPlan& plan, float& local_time) {
    if (plan.clear_local_time) local_time = 0.0f;
    local_time += plan.time_step;
    const int sub = local_time >= plan.fixed_time_step ? int(local_time / plan.fixed_time_step) : 0;
    local_time -= float(sub) * plan.fixed_time_step;
    return float(std::min(sub, plan.max_sub_steps)) * plan.fixed_time_step;
}

void test_bullet_step_passthrough() {
    constexpr float kFixed = 1.0f / 60.0f;

    // Hitches that do not fit in the game's 5 substeps pass through untouched.
    for (float dt : {0.084f, 0.100f, 0.5f}) {
        auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, 0.004f);
        require(!plan.adjusted && !plan.clear_local_time, "a long hitch must not be altered");
        require(plan.time_step == dt && plan.max_sub_steps == 5 && plan.fixed_time_step == kFixed,
                "pass-through preserves original Bullet arguments");
    }

    // Degenerate or sub-1ms steps, variable-step callers (maxSubSteps=0), and NaN/Inf pass through safely.
    for (float dt : {0.0f, -0.01f, 0.0005f, std::nanf(""), INFINITY}) {
        auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, 0.0f);
        require(!plan.adjusted, "zero/negative/sub-1ms/non-finite dt must pass through unchanged");
    }
    auto var_caller = high_fps_physics::plan_bullet_step(0.010f, 0, kFixed, 0.0f);
    require(!var_caller.adjusted, "maxSubSteps==0 callers are left untouched");
}

// Every frame moves Bullet by its own time, so what Bullet moves does not tremble against the camera.
void test_bullet_step_matches_every_frame() {
    constexpr float kFixed = 1.0f / 60.0f;
    for (int ms = 1; ms <= 83; ++ms) {
        float local_time = 0.0f, moved = 0.0f;
        for (int f = 0; f < 50; ++f) {
            const float dt = float(ms) * 0.001f;
            const auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, local_time);
            require(plan.fixed_time_step <= kFixed * 1.051f, "substeps stay at about 1/60 s or less");
            const float now = simulate(plan, local_time);
            require(near(now, dt, 0.00101f) && local_time < 0.00101f, "a frame advances Bullet by its time, to the millisecond");
            moved += now;
        }
        require(near(moved + local_time, 50.0f * float(ms) * 0.001f, 1e-4f), "no time is lost");
    }
    // A steady 60 and 30 fps, in the whole milliseconds the game counts, are equal steps.
    for (const auto& [frames, step] : {std::pair{std::array{17, 17, 16}, kFixed}, std::pair{std::array{33, 34, 33}, 2 * kFixed}}) {
        float left = 0.0f;
        for (int f = 0; f < 300; ++f) {
            const float now = simulate(high_fps_physics::plan_bullet_step(float(frames[size_t(f % 3)]) * 0.001f, 5, kFixed, left), left);
            require(f < 6 || near(now, step, 1e-4f), "60 and 30 fps are perfectly even");
        }
    }
    // The game's own frame rates take no more substeps than before.
    require(int(0.017f / high_fps_physics::plan_bullet_step(0.017f, 5, kFixed, 0.0f).fixed_time_step) == 1, "60 fps: one substep");
    for (float dt : {0.033f, 0.034f}) require(int(dt / high_fps_physics::plan_bullet_step(dt, 5, kFixed, 0.0f).fixed_time_step) == 2, "30 fps: two substeps");
    // Frame times that change from one frame to the next.
    float local_time = 0.0f;
    for (int ms : {16, 17, 25, 18, 40, 13, 14, 33, 90, 17, 16, 22, 60}) {
        const auto plan = high_fps_physics::plan_bullet_step(float(ms) * 0.001f, 5, kFixed, local_time);
        const float before = plan.clear_local_time ? local_time : 0.0f, moved = simulate(plan, local_time);
        if (ms <= 83) require(near(moved, float(ms) * 0.001f + before, 0.0021f), "uneven frames are matched too");
    }
}

void test_bullet_step_lockstep_above_60fps() {
    constexpr float kFixed = 1.0f / 60.0f;

    // Steady high-FPS cadences (72, 90, 120, 144, 240 fps) run exactly 1 substep matching dt with 0 residual.
    for (int fps : {72, 90, 120, 144, 240}) {
        const float dt = 1.0f / float(fps);
        auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, 0.0f);
        require(plan.adjusted && plan.clear_local_time, "above 60 fps enables lockstep");
        require(plan.max_sub_steps == 1, "steady >60 fps runs 1 substep per frame");
        require(near(plan.time_step, dt) && near(plan.fixed_time_step, dt),
                "substep equals frame dt so Bullet advances 1:1 with per-frame objects");
        require(plan.fixed_time_step <= kFixed, "substep never exceeds 1/60s");
    }

    // Integer-millisecond 60 fps alternating 16ms / 17ms frames conserve 100% of elapsed time.
    float local_time = 0.0f;
    double wall = 0.0, simulated = 0.0;
    const int pattern[3] = {16, 17, 17};
    for (int f = 0; f < 300; ++f) {
        const float dt = float(pattern[f % 3]) * 0.001f;
        wall += dt;
        auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, local_time);
        if (plan.clear_local_time) local_time = 0.0f;
        local_time += plan.time_step;
        const int sub = std::min(plan.max_sub_steps, int(local_time / plan.fixed_time_step));
        require(sub >= 1, "no zero-substep stall frames occur on 16/17ms cadence");
        local_time -= float(sub) * plan.fixed_time_step;
        simulated += double(sub) * double(plan.fixed_time_step);
    }
    require(std::fabs(wall - (simulated + local_time)) < 1e-4, "elapsed simulation time is conserved");
}

void test_bullet_step_transition_with_residual() {
    constexpr float kFixed = 1.0f / 60.0f;

    // Transition from <=60 fps with large residual (e.g. 13.8ms + 10ms = 23.8ms > 1/60s) splits into 2 equal substeps.
    auto plan = high_fps_physics::plan_bullet_step(0.0138f, 5, kFixed, 0.010f);
    require(plan.adjusted && plan.clear_local_time, "transition frame clears residual");
    require(plan.max_sub_steps == 2, "combined >1/60s splits into 2 substeps");
    require(near(plan.time_step, 0.0238f) && near(plan.fixed_time_step, 0.0119f),
            "2 equal substeps conserve full time while staying <= 1/60s");
    require(plan.fixed_time_step <= kFixed, "split substep stays <= 1/60s");

    // Small residual that still fits in 1 substep (e.g. 8ms + 3ms = 11ms <= 1/60s) runs 1 substep.
    auto small = high_fps_physics::plan_bullet_step(0.008f, 5, kFixed, 0.003f);
    require(small.adjusted && small.clear_local_time && small.max_sub_steps == 1,
            "small residual folds into 1 substep");
    require(near(small.time_step, 0.011f) && near(small.fixed_time_step, 0.011f),
            "small residual conserved in single substep");
}

void test_zero_g_jump_unobstructed_glides_without_early_snap() {
    high_fps_physics::ZeroGJumpArrival tracker;
    constexpr std::uint32_t kPlayer = 0xa5000000u;
    constexpr std::uint32_t kTarget = kPlayer + high_fps_physics::kPlayerJumpLandTargetOffset;
    constexpr float kSpeed = 6.0f;

    // Unobstructed 72 fps approach (dt=14ms -> 0.084m/frame) must never snap early.
    float dist = 1.50f;
    for (int f = 0; f < 25 && dist > 0.0f; ++f) {
        auto d = tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 14, kSpeed, dist);
        require(!d.snap && d.dt_ms == 14, "unobstructed 72 fps landing glides without intervention");
        dist -= 0.014f * kSpeed;
    }
}

void test_zero_g_jump_stalled_hover_at_high_fps_recovers() {
    constexpr std::uint32_t kPlayer = 0xa5000000u;
    constexpr std::uint32_t kTarget = kPlayer + high_fps_physics::kPlayerJumpLandTargetOffset;
    constexpr float kSpeed = 6.0f;

    // Closed hatch pushes player back to ~0.18m every frame across 72/90/120/144/240 fps.
    for (int fps : {72, 90, 120, 144, 240}) {
        high_fps_physics::ZeroGJumpArrival tracker;
        const int dt_ms = std::max(1, 1000 / fps);
        bool snapped = false;
        int elapsed_ms = 0;
        int stalled_frames = 0;
        for (int f = 0; f < 100; ++f) {
            auto d = tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, dt_ms, kSpeed, 0.18f);
            if (f > 0) {
                elapsed_ms += dt_ms;
                stalled_frames += 1;
            }
            if (d.snap) {
                snapped = true;
                const float boosted_step = float(d.dt_ms) * 0.001f * kSpeed;
                require(boosted_step > 0.18f, "boosted dt_ms guarantees aiMoveTowards native snap");
                require(elapsed_ms >= high_fps_physics::kJumpStallThresholdMs,
                        "snap waits for the stall time threshold before intervening");
                require(stalled_frames >= high_fps_physics::kJumpStallMinFrames,
                        "snap waits for the minimum consecutive stalled frames before intervening");
                break;
            }
        }
        require(snapped, "stalled zero-G landing hover must recover at high fps");
    }

    // A single slow hitch frame inside snap_reach must NOT snap prematurely (needs kJumpStallMinFrames).
    {
        high_fps_physics::ZeroGJumpArrival hitch_tracker;
        auto init = hitch_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 14, kSpeed, 0.42f);
        require(!init.snap, "initial frame inside reach records baseline");
        auto hitch = hitch_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 60, kSpeed, 0.42f);
        require(!hitch.snap && hitch.dt_ms == 60, "single 60ms hitch frame does not trigger stall snap");
    }

    // Far from target (> kMaxJumpSnapRange) must NEVER snap across a room even if blocked.
    high_fps_physics::ZeroGJumpArrival far_tracker;
    for (int f = 0; f < 60; ++f) {
        auto d = far_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateFlight,
                                      kPlayer + high_fps_physics::kPlayerJumpFlightTargetOffset, 14, kSpeed, 2.5f);
        require(!d.snap && d.dt_ms == 14, "mid-room distance never triggers landing snap");
    }

    // Leaving jump state or changing target resets the stall timer and frame count.
    high_fps_physics::ZeroGJumpArrival reset_tracker;
    for (int f = 0; f < 3; ++f)
        reset_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 14, kSpeed, 0.18f);
    reset_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateIdle, kTarget, 14, kSpeed, 0.18f);
    auto after_reset =
        reset_tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 14, kSpeed, 0.18f);
    require(!after_reset.snap, "reset clears accumulated stall time and frame count");
}

void test_zero_g_jump_waits_for_landing_orientation_and_anim() {
    constexpr std::uint32_t kPlayer = 0xa5000000u;
    constexpr std::uint32_t kTarget = kPlayer + high_fps_physics::kPlayerJumpLandTargetOffset;
    constexpr float kSpeed = 4.0f;

    // Simulate a 240 fps landing in front of a door: while aiOrientTo and the landing animation
    // are still running (ready_to_complete == false), capsule rotation temporarily pushes dist
    // from 0.34m out to 0.43m and back down. Must NEVER snap during rotation (no stutter).
    high_fps_physics::ZeroGJumpArrival tracker;
    for (int f = 0; f < 150; ++f) {
        const float dist = f < 50 ? (0.34f + 0.0018f * float(f)) : (0.43f - 0.0025f * float(f - 50));
        auto d = tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 4, kSpeed, dist,
                                  /*ready_to_complete=*/false);
        require(!d.snap && d.dt_ms == 4, "landing must not snap while orientation/anim is still running");
    }

    // Once orientation and landing animation finish, a genuinely blocked landing snaps ONCE.
    bool snapped = false;
    for (int f = 0; f < 40; ++f) {
        auto d = tracker.evaluate(kPlayer, high_fps_physics::kJumpStateLanding, kTarget, 4, kSpeed, 0.18f,
                                  /*ready_to_complete=*/true);
        if (d.snap) {
            snapped = true;
            require(float(d.dt_ms) * 0.001f * kSpeed > 0.18f, "post-rotation snap completes arrival cleanly");
            break;
        }
    }
    require(snapped, "blocked landing still recovers once orientation and animation complete");
}

}  // namespace

int main() {
    try {
        test_bullet_step_passthrough();
        test_bullet_step_matches_every_frame();
        test_bullet_step_lockstep_above_60fps();
        test_bullet_step_transition_with_residual();
        test_zero_g_jump_unobstructed_glides_without_early_snap();
        test_zero_g_jump_stalled_hover_at_high_fps_recovers();
        test_zero_g_jump_waits_for_landing_orientation_and_anim();
        std::cout << "High-FPS physics lockstep and zero-G jump arrival tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
