// Physics and simulation coupling policies for frame rates other than the game's 30 and 60 fps.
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
// Substeps may be this much longer than 1/60 s, so that the whole-millisecond frames of 60 and 30 fps (17 and 34 ms)
// still take one and two.
inline constexpr float kSubStepTolerance = 1.05f;
inline constexpr float kFrameTimeUnitSec = 0.001f;  // the game counts frame times in whole milliseconds

struct BulletStepPlan {
    float time_step = 0.0f;
    int max_sub_steps = 0;
    float fixed_time_step = 0.0f;
    bool clear_local_time = false;
    bool adjusted = false;
};

// GameWorld::update passes (dt_ms * 0.001f, 5, 1.0f / 60.0f) to btDiscreteDynamicsWorld::stepSimulation.
// Bullet then runs as many whole 1/60 s steps as fit and keeps the rest for the next frame, while the camera, lifts,
// pickups and most enemies advance by the time of the frame. Everything Bullet moves (Vandal, severed limbs, enemies in
// a grab) trembles against them unless each frame takes the same number of steps: above 60 fps some frames have none,
// at 50 fps every fifth has two, at 40 fps every second.
//
// Policy: every frame advances Bullet by exactly its own time (and what an earlier frame left over), in the fewest equal
// substeps of about 1/60 s or less. Whole 1/60 s steps are kept where they fit to within a millisecond, and the rest is
// left for the next frame: a steady 60 fps comes in as 17, 17, 16 ms, and equal steps are closer to the real frames
// than those numbers are. A frame too long for max_sub_steps passes through, and Bullet drops the excess.
inline BulletStepPlan plan_bullet_step(float time_step, int max_sub_steps, float fixed_time_step, float local_time) {
    BulletStepPlan out{time_step, max_sub_steps, fixed_time_step, false, false};
    if (!std::isfinite(time_step) || !std::isfinite(fixed_time_step)) return out;
    if (max_sub_steps <= 0 || fixed_time_step <= 0.0f) return out;
    if (time_step < kMinVariableStepSec || time_step > fixed_time_step * float(max_sub_steps)) return out;

    const float rem = std::isfinite(local_time) ? std::clamp(local_time, 0.0f, fixed_time_step) : 0.0f;
    const float total = time_step + rem;
    const int whole = int(total / fixed_time_step);
    const bool fits = whole >= 1 && whole <= max_sub_steps && total - float(whole) * fixed_time_step < kFrameTimeUnitSec;
    const int sub = fits ? whole : std::clamp(int(std::ceil(total / (fixed_time_step * kSubStepTolerance))), 1, max_sub_steps);
    float step = fits ? fixed_time_step : total / float(sub);
    // Bullet counts the substeps as int(total / step): rounding must not cost one
    while (int(total / step) < sub) step = std::nextafter(step, 0.0f);
    out.time_step = total;
    out.max_sub_steps = sub;
    out.fixed_time_step = step;
    out.clear_local_time = true;
    out.adjusted = true;
    return out;
}

// GameObjectPlayable::JumpState values verified in GameObjectPlayable::updateJumping /
// stateTransitionJumping (libDeadSpace.so):
//   - kJumpStateIdle    (0): not jumping / landed
//   - kJumpStateTakeoff (1): orienting toward flight target before launch
//   - kJumpStateFlight  (2): flying toward +0x4b4 (kPlayerJumpFlightTargetOffset)
//   - kJumpStateLanding (3): settling onto +0x504 (kPlayerJumpLandTargetOffset), rotating to +0x4c4
inline constexpr std::uint32_t kJumpStateIdle = 0u;
inline constexpr std::uint32_t kJumpStateTakeoff = 1u;
inline constexpr std::uint32_t kJumpStateFlight = 2u;
inline constexpr std::uint32_t kJumpStateLanding = 3u;

inline constexpr bool is_tracked_jump_state(std::uint32_t state) {
    return state == kJumpStateFlight || state == kJumpStateLanding;
}

// Guest offsets verified in libDeadSpace.so:
//   - GameObject::m_flags: 0x48 (0x40000 = planar/ground-constrained, 0x20000 = stasis)
//   - GameObject::m_visual: 0x4c -> AnimPlayer3D* at +0x18 -> flags at +0x2c (bit 0x2 = playing)
//   - GameObject::m_body (btRigidBody*): 0x58
//       - basis local-Y (world up): +0x08, +0x18, +0x28 (aiOrientTo @ 0x17f100)
//       - origin (btVector3): +0x34 (GameObject::getPos @ 0x82c70)
//   - GameObjectPlayable::m_jumpState: 0x494
//   - GameObjectPlayable::m_jumpNormal: 0x4c4 (target floor normal passed to aiOrientTo in landing)
inline constexpr std::uint32_t kPlayerFlagsOffset = 0x48u;
inline constexpr std::uint32_t kPlayerVisualOffset = 0x4cu;
inline constexpr std::uint32_t kVisualAnimPlayerOffset = 0x18u;
inline constexpr std::uint32_t kAnimPlayerFlagsOffset = 0x2cu;
inline constexpr std::uint32_t kAnimFlagPlaying = 0x2u;
inline constexpr std::uint32_t kPlayerBodyOffset = 0x58u;
inline constexpr std::uint32_t kBodyUpXOffset = 0x08u;
inline constexpr std::uint32_t kBodyUpYOffset = 0x18u;
inline constexpr std::uint32_t kBodyUpZOffset = 0x28u;
inline constexpr std::uint32_t kBodyOriginOffset = 0x34u;
inline constexpr std::uint32_t kPlayerJumpStateOffset = 0x494u;
inline constexpr std::uint32_t kPlayerJumpFlightTargetOffset = 0x4b4u;
inline constexpr std::uint32_t kPlayerJumpNormalOffset = 0x4c4u;
inline constexpr std::uint32_t kPlayerJumpLandTargetOffset = 0x504u;
inline constexpr std::uint32_t kFlagGroundConstrained = 0x40000u;
inline constexpr std::uint32_t kFlagStasis = 0x20000u;
inline constexpr float kJumpOrientReadyDot = 0.999f;      // ~2.5 deg of landing floor normal
inline constexpr float kMinUnitVectorLen = 1e-4f;

inline constexpr int kRefJumpDtMs = 34;                   // ~30 fps reference arrival window
inline constexpr float kJumpSnapReachMultiplier = 1.5f;   // margin over 30 fps single-step distance
inline constexpr float kMinJumpSnapRange = 0.45f;         // covers closed-hatch/lip pushback (e.g. 03_water_02)
inline constexpr float kMaxJumpSnapRange = 0.75f;         // hard ceiling so a jump can never snap across a room
inline constexpr int kJumpStallThresholdMs = 50;          // 50 ms of blocked hover near target
inline constexpr int kJumpStallMinFrames = 3;             // consecutive stalled frames (guards against single-frame hitches)
inline constexpr float kJumpProgressEpsilon = 0.005f;     // 5 mm of net progress resets stall timer
inline constexpr float kJumpArrivalEpsilonMeters = 0.001f;
inline constexpr int kJumpSnapDtMarginMs = 2;             // ensures boosted step^2 > dist^2 in aiMoveTowards

struct ZeroGJumpDecision {
    int dt_ms = 0;
    bool snap = false;
};

// Detects when GameObjectPlayable::updateJumping (kJumpStateFlight or kJumpStateLanding) stalls
// hovering within close landing reach of its target because high-FPS small dt_ms shrinks
// aiMoveTowards's per-frame snap threshold (step = dt * speed) below Bullet's collision pushback.
// Unobstructed jumps glide smoothly at full frame rate; in kJumpStateLanding, snapping also waits
// until landing orientation and the landing animation finish (otherwise Bullet pushes the rotating
// capsule back out on every frame, causing repeated snaps/stuttering near doors).
class ZeroGJumpArrival {
public:
    void reset() {
        player_ = 0;
        jump_state_ = kJumpStateIdle;
        target_addr_ = 0;
        best_dist_ = 0.0f;
        stalled_ms_ = 0;
        stalled_frames_ = 0;
    }

    ZeroGJumpDecision evaluate(std::uint32_t player, std::uint32_t jump_state, std::uint32_t target_addr,
                               int dt_ms, float speed, float dist, bool ready_to_complete = true) {
        if (!player || !is_tracked_jump_state(jump_state) || dt_ms <= 0 ||
            !std::isfinite(speed) || speed <= 0.0f || !std::isfinite(dist) || dist < 0.0f) {
            reset();
            return {dt_ms, false};
        }

        const float step_now = float(dt_ms) * 0.001f * speed;
        if (dist <= kJumpArrivalEpsilonMeters || step_now > dist) {
            // Native aiMoveTowards already reaches and snaps on this frame.
            reset();
            return {dt_ms, false};
        }

        if (player != player_ || jump_state != jump_state_ || target_addr != target_addr_) {
            player_ = player;
            jump_state_ = jump_state;
            target_addr_ = target_addr;
            best_dist_ = dist;
            stalled_ms_ = 0;
            stalled_frames_ = 0;
            return {dt_ms, false};
        }

        if (!ready_to_complete) {
            best_dist_ = dist;
            stalled_ms_ = 0;
            stalled_frames_ = 0;
            return {dt_ms, false};
        }

        const float ref_step = speed * (float(kRefJumpDtMs) * 0.001f);
        const float snap_reach = std::clamp(std::max(ref_step * kJumpSnapReachMultiplier, kMinJumpSnapRange),
                                            kMinJumpSnapRange, kMaxJumpSnapRange);
        if (dist > snap_reach) {
            if (dist < best_dist_) best_dist_ = dist;
            stalled_ms_ = 0;
            stalled_frames_ = 0;
            return {dt_ms, false};
        }

        if (dist + kJumpProgressEpsilon < best_dist_) {
            best_dist_ = dist;
            stalled_ms_ = 0;
            stalled_frames_ = 0;
            return {dt_ms, false};
        }

        stalled_ms_ += dt_ms;
        stalled_frames_ += 1;
        if (stalled_ms_ < kJumpStallThresholdMs || stalled_frames_ < kJumpStallMinFrames) return {dt_ms, false};

        const int needed_ms = std::max(dt_ms, int(std::ceil((dist / speed) * 1000.0f)) + kJumpSnapDtMarginMs);
        reset();
        return {needed_ms, true};
    }

private:
    std::uint32_t player_ = 0;
    std::uint32_t jump_state_ = kJumpStateIdle;
    std::uint32_t target_addr_ = 0;
    float best_dist_ = 0.0f;
    int stalled_ms_ = 0;
    int stalled_frames_ = 0;
};

}  // namespace high_fps_physics
