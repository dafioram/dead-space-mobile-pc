#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace floor_drop_fixes {

// ---------------------------------------------------------------------------
// 1. Mines doorway floor collision patch (env_mines.m3g / env_cor_door_right)
// ---------------------------------------------------------------------------
// In retail env_mines.m3g (Android, iOS, and iPad 2), env_cor_door_right's
// collision_floor is an unmodified 10-vertex / 8-triangle copy of env_cor_L_08
// (which has rock pillars on both +/-X walls). On env_cor_door_left the artist
// added 1 triangle to fill the doorway side, but forgot the matching triangle
// on env_cor_door_right's +X doorway, leaving a ~1.15 m x 2.67 m hole right
// outside all 8 env_cor_door_right doorways in 02_mines_02.

inline constexpr std::int32_t kDoorRightExpectedVertices = 10;
inline constexpr std::int32_t kDoorRightExpectedTriangles = 8;
inline constexpr std::size_t kDoorRightRetailIndexCount = 24;
inline constexpr std::int32_t kDoorRightPatchedTriangles = 9;
inline constexpr std::size_t kDoorRightPatchedIndexCount = 27;

// Exact retail triangle list unpacked from env_cor_door_right/collision_floor.
inline constexpr std::array<std::int32_t, kDoorRightRetailIndexCount> kDoorRightRetailIndices = {
    0, 1, 2,
    3, 2, 4,
    5, 6, 7,
    6, 4, 2,
    6, 2, 7,
    8, 7, 9,
    1, 9, 7,
    1, 7, 2,
};

// Missing doorway wedge: v0=(+3.341, 0, -5.333), v2=(+1.854, 0, -4.000),
// v3=(+3.341, 0, -2.667). Winding (0, 2, 3) yields +Y normal matching all 8
// retail floor triangles and env_cor_door_left's 9th triangle.
inline constexpr std::array<std::int32_t, 3> kDoorRightMissingTriangle = {0, 2, 3};

inline bool is_mines_door_right_floor_chain(std::string_view parent_name,
                                            std::string_view grandparent_name) {
    return parent_name == "collision_floor" &&
           grandparent_name.starts_with("env_cor_door_right");
}

inline bool matches_door_right_floor_mesh(std::int32_t num_vertices,
                                          std::int32_t num_triangles,
                                          const std::int32_t* indices,
                                          std::size_t index_count) {
    if (num_vertices != kDoorRightExpectedVertices ||
        num_triangles != kDoorRightExpectedTriangles ||
        !indices || index_count != kDoorRightRetailIndexCount) {
        return false;
    }
    for (std::size_t i = 0; i < kDoorRightRetailIndexCount; ++i) {
        if (indices[i] != kDoorRightRetailIndices[i]) return false;
    }
    return true;
}

inline std::array<std::int32_t, kDoorRightPatchedIndexCount> build_patched_door_right_indices(
    const std::int32_t* retail_indices) {
    std::array<std::int32_t, kDoorRightPatchedIndexCount> out{};
    for (std::size_t i = 0; i < kDoorRightRetailIndexCount; ++i) {
        out[i] = retail_indices[i];
    }
    for (std::size_t i = 0; i < 3; ++i) {
        out[kDoorRightRetailIndexCount + i] = kDoorRightMissingTriangle[i];
    }
    return out;
}

// ---------------------------------------------------------------------------
// 2. Enemy-dropped GameObjectPickup floor-spawn guard + fall rescue
// ---------------------------------------------------------------------------
// GameObject::dropPickup spawns a pickup sphere directly at the enemy's
// locator_pickup bone with zero floor check. When an enemy dies on a slope or
// in a low death pose, locator_pickup can dip below the zero-thickness
// collision_floor sheet; Bullet CCD cannot catch a body that starts underneath
// the floor, so gravity drops it straight into the void.

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    constexpr bool operator==(const Vec3&) const = default;
};

struct FloorRayHit {
    bool hit = false;
    float y = 0.0f;
    float normal_y = 0.0f;
};

struct ProbeSegment {
    Vec3 from{};
    Vec3 to{};
    bool valid = false;
};

struct SpawnFixDecision {
    Vec3 pos{};
    bool adjusted = false;
    bool relocated_to_owner = false;
    float floor_y = 0.0f;
    bool has_floor = false;
};

inline constexpr float kDefaultPickupRadius = 0.12f;
inline constexpr float kMinPickupRadius = 0.05f;
inline constexpr float kMaxPickupRadius = 0.40f;
inline constexpr float kFloorClearanceMargin = 0.05f;
inline constexpr float kMinFloorNormalY = 0.25f;
inline constexpr float kProbeAboveOffset = 1.0f;
inline constexpr float kProbeBelowOffset = 2.0f;
inline constexpr float kMaxLiftAbovePickup = 2.0f;
inline constexpr float kRescueFallThreshold = 2.0f;
inline constexpr int kTrackMaxSteps = 240;  // ~4 s at 60 Hz while falling (State == 0)
inline constexpr std::size_t kMaxTrackedPickups = 16;

inline bool is_finite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline float compute_pickup_clearance(float radius) {
    const float r = (std::isfinite(radius) && radius > 0.0f) ? radius : kDefaultPickupRadius;
    return std::clamp(r, kMinPickupRadius, kMaxPickupRadius) + kFloorClearanceMargin;
}

inline ProbeSegment compute_probe_segment(const Vec3& target_xz, float ref_y_a, float ref_y_b) {
    if (!std::isfinite(target_xz.x) || !std::isfinite(target_xz.z) ||
        !std::isfinite(ref_y_a) || !std::isfinite(ref_y_b)) {
        return {};
    }
    const float top_y = std::max(ref_y_a, ref_y_b) + kProbeAboveOffset;
    const float bot_y = std::min(ref_y_a, ref_y_b) - kProbeBelowOffset;
    return ProbeSegment{
        Vec3{target_xz.x, top_y, target_xz.z},
        Vec3{target_xz.x, bot_y, target_xz.z},
        true,
    };
}

inline bool is_valid_floor_hit(const FloorRayHit& h) {
    return h.hit && std::isfinite(h.y) && std::isfinite(h.normal_y) &&
           h.normal_y >= kMinFloorNormalY;
}

inline SpawnFixDecision decide_spawn_fix(const Vec3& pickup_pos,
                                         const Vec3& owner_pos,
                                         bool has_owner,
                                         float radius,
                                         const FloorRayHit& primary_hit,
                                         const FloorRayHit& owner_hit) {
    SpawnFixDecision out{pickup_pos, false, false, 0.0f, false};
    if (!is_finite(pickup_pos)) return out;

    const float clearance = compute_pickup_clearance(radius);
    if (is_valid_floor_hit(primary_hit)) {
        out.floor_y = primary_hit.y;
        out.has_floor = true;
        const float target_y = primary_hit.y + clearance;
        const float lift = target_y - pickup_pos.y;
        if (lift > 0.0f && lift <= kMaxLiftAbovePickup) {
            out.pos = Vec3{pickup_pos.x, target_y, pickup_pos.z};
            out.adjusted = true;
        }
        return out;
    }

    // Primary ray missed static floor (e.g. locator_pickup poked outside a wall
    // or over a floor seam). Fall back to the dropping enemy's floor position.
    if (has_owner && is_finite(owner_pos) && is_valid_floor_hit(owner_hit)) {
        const float target_y = owner_hit.y + clearance;
        if (std::fabs(target_y - owner_pos.y) <= kMaxLiftAbovePickup) {
            out.pos = Vec3{owner_pos.x, target_y, owner_pos.z};
            out.adjusted = true;
            out.relocated_to_owner = true;
            out.floor_y = owner_hit.y;
            out.has_floor = true;
        }
    }
    return out;
}

// Tracks recently spawned pickups while they fall (State == 0) in non-zero-G
// environments. If one drops more than kRescueFallThreshold below its safe
// floor position (e.g. through an unpatched seam), it is rescued once.
class FallingPickupTracker {
  public:
    struct Entry {
        std::uint32_t pickup = 0;
        Vec3 safe_pos{};
        int steps_remaining = 0;
        bool active = false;
    };

    void track(std::uint32_t pickup, const Vec3& safe_pos) {
        if (!pickup || !is_finite(safe_pos)) return;
        for (auto& e : entries_) {
            if (e.active && e.pickup == pickup) {
                e.safe_pos = safe_pos;
                e.steps_remaining = kTrackMaxSteps;
                return;
            }
        }
        for (auto& e : entries_) {
            if (!e.active) {
                e = Entry{pickup, safe_pos, kTrackMaxSteps, true};
                return;
            }
        }
        entries_[next_] = Entry{pickup, safe_pos, kTrackMaxSteps, true};
        next_ = (next_ + 1) % kMaxTrackedPickups;
    }

    void retire(std::uint32_t pickup) {
        for (auto& e : entries_) {
            if (e.active && e.pickup == pickup) e.active = false;
        }
    }

    // Check one entry on a physics step: expires after kTrackMaxSteps, returns
    // true (and disarms the entry so it rescues at most once) if current_y fell
    // below safe_pos.y - kRescueFallThreshold.
    bool check_and_consume(std::size_t index, float current_y, Vec3& out_rescue_pos) {
        if (index >= kMaxTrackedPickups) return false;
        Entry& e = entries_[index];
        if (!e.active) return false;
        if (!std::isfinite(current_y)) {
            e.active = false;
            return false;
        }
        if (current_y < e.safe_pos.y - kRescueFallThreshold) {
            out_rescue_pos = e.safe_pos;
            e.active = false;
            return true;
        }
        if (--e.steps_remaining <= 0) e.active = false;
        return false;
    }

    const std::array<Entry, kMaxTrackedPickups>& entries() const { return entries_; }

    bool any_active() const {
        for (const auto& e : entries_) {
            if (e.active) return true;
        }
        return false;
    }

    void reset() {
        entries_.fill(Entry{});
        next_ = 0;
    }

  private:
    std::array<Entry, kMaxTrackedPickups> entries_{};
    std::size_t next_ = 0;
};

void install();

}  // namespace floor_drop_fixes
