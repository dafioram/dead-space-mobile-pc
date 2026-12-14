// High-FPS (>60 Hz) physics and simulation coupling policies.
// Pure, asset-free logic so frame-rate behavior can be unit-tested standalone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace high_fps_physics {

// Guest btDiscreteDynamicsWorld::m_localTime offset verified in libDeadSpace.so
// (_ZN23btDiscreteDynamicsWorld14stepSimulationEfif at +0x30: vldr s15, [r4, #0xfc]).
inline constexpr std::uint32_t kBulletLocalTimeOffset = 0xfcu;

// Minimum variable substep (1 ms) below which Bullet accumulates normally instead of
// running a near-zero-dt impulse solve.
inline constexpr float kMinVariableStepSec = 0.001f;

struct BulletStepPlan {
    float time_step = 0.0f;
    int max_sub_steps = 0;
    float fixed_time_step = 0.0f;
    bool clear_local_time = false;
    bool adjusted = false;
};

// GameWorld::update passes (dt_ms * 0.001f, 5, 1.0f / 60.0f) to btDiscreteDynamicsWorld::stepSimulation.
// Above 60 fps (dt < 1/60 s), Bullet skips substeps on frames where m_localTime < 1/60 s while
// GameObjectLift, CameraController, GameObjectPickup, and direct-transform AI still advance every
// render frame, causing 12-30 Hz vibration on moving gondolas and grappling enemies.
//
// Policy:
// - At <= 60 fps (time_step >= fixed_time_step): pass through unchanged.
// - At > 60 fps (kMinVariableStepSec <= time_step < fixed_time_step): fold any residual
//   m_localTime into the current frame and run 1 exact substep (or 2 equal substeps on a
//   single <=60 -> >60 transition frame when time_step + residual > fixed_time_step),
//   clearing m_localTime to 0 so Bullet and per-frame objects stay in 1:1 lockstep with
//   zero time drift and max substep <= fixed_time_step.
inline BulletStepPlan plan_bullet_step(float time_step, int max_sub_steps, float fixed_time_step, float local_time) {
    BulletStepPlan out{time_step, max_sub_steps, fixed_time_step, false, false};
    if (!std::isfinite(time_step) || !std::isfinite(fixed_time_step)) return out;
    if (max_sub_steps <= 0 || fixed_time_step <= 0.0f) return out;
    if (time_step < kMinVariableStepSec || time_step >= fixed_time_step) return out;

    const float rem = std::isfinite(local_time) ? std::clamp(local_time, 0.0f, fixed_time_step) : 0.0f;
    const float total = time_step + rem;
    if (total <= fixed_time_step) {
        out.time_step = total;
        out.max_sub_steps = 1;
        out.fixed_time_step = total;
    } else {
        const int sub = std::min(max_sub_steps, 2);
        out.time_step = total;
        out.max_sub_steps = sub;
        out.fixed_time_step = total / float(sub);
    }
    out.clear_local_time = true;
    out.adjusted = true;
    return out;
}

}  // namespace high_fps_physics
