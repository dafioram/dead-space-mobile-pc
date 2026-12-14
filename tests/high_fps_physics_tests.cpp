#include "high_fps_physics.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

bool near(float a, float b, float eps = 1e-6f) {
    return std::fabs(a - b) <= eps;
}

void test_bullet_step_passthrough_at_or_below_60fps() {
    constexpr float kFixed = 1.0f / 60.0f;

    // 30 fps (33 ms) and exact 60 fps (1/60 s) and slow hitches pass through untouched.
    for (float dt : {kFixed, 0.017f, 0.033f, 0.050f, 0.100f}) {
        auto plan = high_fps_physics::plan_bullet_step(dt, 5, kFixed, 0.004f);
        require(!plan.adjusted && !plan.clear_local_time, "dt >= 1/60s must not be altered");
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

}  // namespace

int main() {
    try {
        test_bullet_step_passthrough_at_or_below_60fps();
        test_bullet_step_lockstep_above_60fps();
        test_bullet_step_transition_with_residual();
        std::cout << "High-FPS physics lockstep tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
