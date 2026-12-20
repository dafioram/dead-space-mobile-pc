#include "floor_drop_fixes.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

int g_failures = 0;

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

void check(bool ok, const char* name) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_failures;
}

}  // namespace

int main() {
    using namespace floor_drop_fixes;

    // --- 1. Mines env_cor_door_right/collision_floor patch ---
    check(is_mines_door_right_floor_chain("collision_floor", "env_cor_door_right"),
          "matches base env_cor_door_right/collision_floor");
    check(is_mines_door_right_floor_chain("collision_floor", "env_cor_door_right_15"),
          "matches instanced env_cor_door_right_15/collision_floor");
    check(!is_mines_door_right_floor_chain("collision_floor", "env_cor_door_left"),
          "does not match env_cor_door_left");
    check(!is_mines_door_right_floor_chain("collision_floor", "env_cor_L_08"),
          "does not match env_cor_L_08");
    check(!is_mines_door_right_floor_chain("collision_wall", "env_cor_door_right"),
          "does not match collision_wall");

    check(matches_door_right_floor_mesh(10, 8, kDoorRightRetailIndices.data(),
                                        kDoorRightRetailIndices.size()),
          "matches exact 10v/8t retail env_cor_door_right index buffer");
    check(!matches_door_right_floor_mesh(13, 9, kDoorRightRetailIndices.data(),
                                         kDoorRightRetailIndices.size()),
          "rejects already-patched 13v/9t mesh");

    auto altered = kDoorRightRetailIndices;
    altered[0] = 9;
    check(!matches_door_right_floor_mesh(10, 8, altered.data(), altered.size()),
          "rejects mismatched triangle indices");

    const auto patched = build_patched_door_right_indices(kDoorRightRetailIndices.data());
    check(patched.size() == kDoorRightPatchedIndexCount, "patched index buffer has 27 indices (9 tris)");
    check(patched[24] == 0 && patched[25] == 2 && patched[26] == 3,
          "appended missing doorway triangle (0, 2, 3)");

    // Verify +Y normal on the appended triangle using exact retail vertex coords.
    const Vec3 v0{+3.341f, 0.0f, -5.333f};
    const Vec3 v2{+1.854f, 0.0f, -4.000f};
    const Vec3 v3{+3.341f, 0.0f, -2.667f};
    const float ux = v2.x - v0.x, uz = v2.z - v0.z;
    const float vx = v3.x - v0.x, vz = v3.z - v0.z;
    const float ny = uz * vx - ux * vz;
    check(ny > 3.9f && ny < 4.0f, "missing triangle (0, 2, 3) has +Y upward normal matching retail tris");

    // --- 2. Pickup floor-spawn guard ---
    check(near(compute_pickup_clearance(0.12f), 0.17f), "clearance = radius + 0.05m margin");
    check(near(compute_pickup_clearance(0.0f), kDefaultPickupRadius + kFloorClearanceMargin),
          "non-positive radius falls back to default");
    check(near(compute_pickup_clearance(5.0f), kMaxPickupRadius + kFloorClearanceMargin),
          "huge radius clamped to max");

    const auto seg = compute_probe_segment(Vec3{4.0f, 0.0f, 5.0f}, -0.3f, 0.2f);
    check(seg.valid && near(seg.from.y, 1.2f) && near(seg.to.y, -2.3f),
          "probe segment spans max(y)+1m down to min(y)-2m");
    check(!compute_probe_segment(Vec3{NAN, 0.0f, 0.0f}, 0.0f, 0.0f).valid,
          "non-finite probe fails closed");

    // Spawn below floor -> lifted directly to floor_y + clearance (not origin + clearance!).
    {
        const auto d = decide_spawn_fix(
            Vec3{2.0f, -0.45f, 3.0f}, Vec3{2.0f, 0.0f, 3.0f}, true, 0.12f,
            FloorRayHit{true, 0.0f, 1.0f}, FloorRayHit{});
        check(d.adjusted && !d.relocated_to_owner && near(d.pos.y, 0.17f) &&
                  near(d.pos.x, 2.0f) && near(d.pos.z, 3.0f),
              "pickup spawned 0.45m below floor lifts to floor_y + clearance");
    }

    // Spawn well above floor -> untouched.
    {
        const auto d = decide_spawn_fix(
            Vec3{2.0f, 0.80f, 3.0f}, Vec3{2.0f, 0.0f, 3.0f}, true, 0.12f,
            FloorRayHit{true, 0.0f, 1.0f}, FloorRayHit{});
        check(!d.adjusted && d.has_floor && near(d.pos.y, 0.80f),
              "pickup already above floor is left unchanged");
    }

    // Ceiling / inverted normal hit rejected.
    {
        const auto d = decide_spawn_fix(
            Vec3{2.0f, -0.20f, 3.0f}, Vec3{2.0f, 0.0f, 3.0f}, false, 0.12f,
            FloorRayHit{true, 0.5f, -1.0f}, FloorRayHit{});
        check(!d.adjusted && !d.has_floor, "downward ceiling normal is ignored");
    }

    // Primary ray misses (locator_pickup outside wall/seam) -> relocates to owner's floor.
    {
        const auto d = decide_spawn_fix(
            Vec3{5.0f, 0.10f, 3.0f}, Vec3{4.2f, 0.05f, 3.0f}, true, 0.12f,
            FloorRayHit{false, 0.0f, 0.0f}, FloorRayHit{true, 0.0f, 0.95f});
        check(d.adjusted && d.relocated_to_owner &&
                  near(d.pos.x, 4.2f) && near(d.pos.y, 0.17f) && near(d.pos.z, 3.0f),
              "missed primary ray relocates pickup onto owner's floor");
    }

    // Both rays miss -> fail closed.
    {
        const auto d = decide_spawn_fix(
            Vec3{5.0f, 0.10f, 3.0f}, Vec3{4.2f, 0.05f, 3.0f}, true, 0.12f,
            FloorRayHit{false, 0.0f, 0.0f}, FloorRayHit{false, 0.0f, 0.0f});
        check(!d.adjusted && !d.has_floor, "fails closed when no floor hit exists");
    }

    // --- 3. FallingPickupTracker rescue ---
    {
        FallingPickupTracker tracker;
        tracker.track(0x1000u, Vec3{1.0f, 0.2f, 2.0f});
        check(tracker.any_active(), "tracker activates on track()");
        Vec3 rescue{};
        check(!tracker.check_and_consume(0, -1.0f, rescue),
              "normal drop above threshold does not trigger rescue");
        check(tracker.check_and_consume(0, -2.5f, rescue) && near(rescue.y, 0.2f),
              "drop > 2m below safe_pos triggers one-shot rescue");
        check(!tracker.any_active(), "entry disarms after rescue");
    }

    {
        FallingPickupTracker tracker;
        tracker.track(0x2000u, Vec3{0.0f, 0.0f, 0.0f});
        Vec3 rescue{};
        bool rescued = false;
        for (int s = 0; s < kTrackMaxSteps; ++s) {
            rescued |= tracker.check_and_consume(0, 0.0f, rescue);
        }
        check(!rescued, "stays active without rescuing while on floor");
        check(!tracker.any_active(), "tracker entry expires after kTrackMaxSteps");
    }

    if (g_failures == 0) {
        std::printf("All floor_drop_fixes tests passed.\n");
        return EXIT_SUCCESS;
    }
    std::printf("%d test(s) FAILED.\n", g_failures);
    return EXIT_FAILURE;
}
