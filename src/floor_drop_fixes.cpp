#include "floor_drop_fixes.h"

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"

#include <SDL.h>

#include <cstring>
#include <string>
#include <vector>

namespace floor_drop_fixes {
namespace {

// Verified libDeadSpace.so (ARMv7) struct offsets:
//   m3g::Object3D::m_name          +0x24  (eastl::basic_string<uint16_t> {begin, end})
//   m3g::Node::m_parent            +0x128 (m3g::Node*)
//   btTriangleIndexVertexArray:
//     m_indexedMeshes.m_size       +0x18  (s32)
//     m_indexedMeshes.m_data       +0x20  (btIndexedMesh*, stride 0x20)
//   btIndexedMesh (32 bytes):
//     m_numTriangles               +0x00  (s32)
//     m_triangleIndexBase          +0x04  (int32_t*)
//     m_triangleIndexStride        +0x08  (s32 = 12)
//     m_numVertices                +0x0c  (s32)
//   GameObject:
//     m_world                      +0x10  (GameWorld*, m_collisionWorld at +0x0c)
//     m_flags                      +0x48  (bit 0 = destroyed)
//     m_rigidBody                  +0x58  (btRigidBody*)
//     m_colGroup                   +0x118 (s32)
//     m_colMask                    +0x11c (s32)
//     m_floorRayMask               +0x120 (s32, initialized to 1 = static floor)
//   GameObjectPickup:
//     m_state                      +0x1e4 (0 = spawn arc/falling, 1 = settled, 2 = collected)
//   btRigidBody:
//     m_worldTransform.m_origin    +0x34  (float x, y, z)
//     m_linearVelocity             +0x130 (float vx, vy, vz)
//     m_angularVelocity            +0x154 (float wx, wy, wz)
//   Tweaks:
//     m_pickupRadius               +0xd6c (float)

constexpr u32 kM3gNameOffset = 0x24;
constexpr u32 kM3gParentOffset = 0x128;

constexpr u32 kTivaSizeOffset = 0x18;
constexpr u32 kTivaDataOffset = 0x20;
constexpr u32 kIndexedMeshStride = 0x20;

constexpr u32 kObjWorldOffset = 0x10;
constexpr u32 kWorldColWorldOffset = 0x0c;
constexpr u32 kObjFlagsOffset = 0x48;
constexpr u32 kObjBodyOffset = 0x58;
constexpr u32 kObjColGroupOffset = 0x118;
constexpr u32 kObjFloorRayMaskOffset = 0x120;
constexpr u32 kPickupStateOffset = 0x1e4;

constexpr u32 kBodyOriginOffset = 0x34;
constexpr u32 kBodyLinearVelOffset = 0x130;
constexpr u32 kBodyAngularVelOffset = 0x154;

constexpr u32 kTweaksPickupRadiusOffset = 0xd6c;
constexpr u32 kRayCbSize = 0x58;
constexpr u32 kDropOwnerMaxAgeMs = 100;

// Reusable pool for patched 27-int index buffers (02_mines_02 has 8 doorways;
// 32 slots handles 4x the level safely without leaking across reloads).
constexpr std::size_t kMaxPatchedIndexBuffers = 32;

float read_f32(u32 addr) {
    const u32 bits = mem::r32(addr);
    float v = 0.0f;
    std::memcpy(&v, &bits, 4);
    return v;
}

void write_f32(u32 addr, float v) {
    u32 bits = 0;
    std::memcpy(&bits, &v, 4);
    mem::w32(addr, bits);
}

bool read_vec3(u32 addr, Vec3& out) {
    if (!addr || !mem::range_mapped(addr, 12)) return false;
    out = Vec3{read_f32(addr), read_f32(addr + 4), read_f32(addr + 8)};
    return is_finite(out);
}

void write_vec3(u32 addr, const Vec3& v) {
    write_f32(addr, v.x);
    write_f32(addr + 4, v.y);
    write_f32(addr + 8, v.z);
}

std::string read_m3g_node_name(u32 node) {
    if (!node || !mem::range_mapped(node + kM3gNameOffset, 8)) return {};
    const u32 begin = mem::r32(node + kM3gNameOffset);
    const u32 end = mem::r32(node + kM3gNameOffset + 4);
    if (!begin || end <= begin) return {};
    const u32 bytes = end - begin;
    if ((bytes & 1u) || bytes > 512u || !mem::range_mapped(begin, bytes)) return {};
    std::string out;
    out.reserve(bytes / 2);
    for (u32 off = 0; off < bytes; off += 2) {
        const u16 ch = mem::r16(begin + off);
        if (ch == 0) break;
        out.push_back(ch < 128 ? char(ch) : '?');
    }
    return out;
}

u32 read_m3g_parent(u32 node) {
    if (!node || !mem::range_mapped(node + kM3gParentOffset, 4)) return 0;
    return mem::r32(node + kM3gParentOffset);
}

// ---------------------------------------------------------------------------
// 1. Mines env_cor_door_right/collision_floor runtime patch
// ---------------------------------------------------------------------------

struct MinesFloorPatchState {
    std::vector<u32> pending_submesh_indices;
    u32 expected_submesh_count = 0;
    u32 index_pool_base = 0;
    std::size_t next_pool_slot = 0;
};

MinesFloorPatchState g_mines_floor;

void on_create_static_mesh(cpu::Ctx& c) {
    g_mines_floor.pending_submesh_indices.clear();
    g_mines_floor.expected_submesh_count = 0;

    // Signature: shared_ptr<ShapeContainer> createStaticMesh(const vector<RCP<m3g::Mesh>>& meshes, const Node* root)
    // ARM sret in r0 -> r1 = meshes vector*, r2 = root node*.
    const u32 vec_ptr = c.arg(1);
    if (!vec_ptr || !mem::range_mapped(vec_ptr, 8)) return;
    const u32 begin = mem::r32(vec_ptr);
    const u32 end = mem::r32(vec_ptr + 4);
    if (!begin || end <= begin || ((end - begin) & 3u)) return;
    const u32 count = (end - begin) / 4;
    if (count > 8192u || !mem::range_mapped(begin, end - begin)) return;

    for (u32 i = 0; i < count; ++i) {
        const u32 mesh = mem::r32(begin + i * 4);
        if (!mesh) continue;
        const u32 parent = read_m3g_parent(mesh);
        if (!parent) continue;
        const u32 grandparent = read_m3g_parent(parent);
        if (!grandparent) continue;
        const std::string p_name = read_m3g_node_name(parent);
        if (p_name != "collision_floor") continue;
        const std::string gp_name = read_m3g_node_name(grandparent);
        if (is_mines_door_right_floor_chain(p_name, gp_name)) {
            g_mines_floor.pending_submesh_indices.push_back(i);
        }
    }
    if (!g_mines_floor.pending_submesh_indices.empty()) {
        g_mines_floor.expected_submesh_count = count;
    }
}

void on_bvh_triangle_mesh_ctor(cpu::Ctx& c) {
    if (g_mines_floor.pending_submesh_indices.empty()) return;

    const std::vector<u32> targets = std::move(g_mines_floor.pending_submesh_indices);
    const u32 expected_count = g_mines_floor.expected_submesh_count;
    g_mines_floor.pending_submesh_indices.clear();
    g_mines_floor.expected_submesh_count = 0;

    const u32 mesh_iface = c.arg(1);
    if (!mesh_iface || !mem::range_mapped(mesh_iface + kTivaSizeOffset, 12)) return;
    const u32 num_parts = mem::r32(mesh_iface + kTivaSizeOffset);
    const u32 parts_base = mem::r32(mesh_iface + kTivaDataOffset);
    if (num_parts != expected_count || !parts_base ||
        !mem::range_mapped(parts_base, num_parts * kIndexedMeshStride)) {
        return;
    }

    if (!g_mines_floor.index_pool_base) {
        g_mines_floor.index_pool_base = mem::data_alloc(
            u32(kMaxPatchedIndexBuffers * kDoorRightPatchedIndexCount * sizeof(std::int32_t)), 4);
    }
    if (!g_mines_floor.index_pool_base) return;

    int patched = 0;
    for (const u32 idx : targets) {
        if (idx >= num_parts) continue;
        const u32 part = parts_base + idx * kIndexedMeshStride;
        const auto num_tris = std::int32_t(mem::r32(part + 0x00));
        const u32 idx_base = mem::r32(part + 0x04);
        const auto idx_stride = std::int32_t(mem::r32(part + 0x08));
        const auto num_verts = std::int32_t(mem::r32(part + 0x0c));
        if (idx_stride != 12 || !idx_base ||
            !mem::range_mapped(idx_base, u32(kDoorRightRetailIndexCount * sizeof(std::int32_t)))) {
            continue;
        }
        std::array<std::int32_t, kDoorRightRetailIndexCount> retail{};
        for (std::size_t k = 0; k < kDoorRightRetailIndexCount; ++k) {
            retail[k] = std::int32_t(mem::r32(idx_base + u32(k * 4)));
        }
        if (!matches_door_right_floor_mesh(num_verts, num_tris, retail.data(), retail.size())) {
            continue;
        }
        const auto expanded = build_patched_door_right_indices(retail.data());
        const u32 dst = g_mines_floor.index_pool_base +
                        u32(g_mines_floor.next_pool_slot * kDoorRightPatchedIndexCount * sizeof(std::int32_t));
        g_mines_floor.next_pool_slot = (g_mines_floor.next_pool_slot + 1) % kMaxPatchedIndexBuffers;
        for (std::size_t k = 0; k < kDoorRightPatchedIndexCount; ++k) {
            mem::w32(dst + u32(k * 4), u32(expanded[k]));
        }
        mem::w32(part + 0x00, u32(kDoorRightPatchedTriangles));
        mem::w32(part + 0x04, dst);
        ++patched;
    }
    if (patched > 0) {
        LOGI("collision fix: sealed %d env_cor_door_right doorway floor gap(s)", patched);
    }
}

// ---------------------------------------------------------------------------
// 2. Enemy-dropped GameObjectPickup floor-spawn guard + fall rescue
// ---------------------------------------------------------------------------

struct PickupGuardRuntime {
    u32 fn_ray_test = 0;
    u32 fn_is_zero_g = 0;
    u32 fn_register_movement = 0;
    u32 fn_tweaks_get = 0;
    u32 vtbl_closest_ray_cb = 0;
    u32 vtbl_pickup = 0;

    u32 scratch_from = 0;  // 16 bytes
    u32 scratch_to = 0;    // 16 bytes
    u32 scratch_cb = 0;    // 0x58 bytes

    bool have_owner_pos = false;
    Vec3 owner_pos{};
    u32 owner_tick = 0;

    FallingPickupTracker tracker;
};

PickupGuardRuntime g_pickup_guard;

bool ensure_ray_scratch() {
    if (!g_pickup_guard.scratch_from) {
        const u32 base = mem::data_alloc(16 + 16 + kRayCbSize, 16);
        if (!base) return false;
        g_pickup_guard.scratch_from = base;
        g_pickup_guard.scratch_to = base + 16;
        g_pickup_guard.scratch_cb = base + 32;
    }
    return true;
}

bool read_game_object_origin(u32 obj, Vec3& out) {
    if (!obj || !mem::range_mapped(obj + kObjBodyOffset, 4)) return false;
    const u32 body = mem::r32(obj + kObjBodyOffset);
    if (!body || !mem::range_mapped(body + kBodyOriginOffset, 12)) return false;
    return read_vec3(body + kBodyOriginOffset, out);
}

float read_pickup_radius() {
    if (!g_pickup_guard.fn_tweaks_get) return kDefaultPickupRadius;
    const u32 tweaks = cpu::call(g_pickup_guard.fn_tweaks_get, {});
    if (!tweaks || !mem::range_mapped(tweaks + kTweaksPickupRadiusOffset, 4)) {
        return kDefaultPickupRadius;
    }
    const float r = read_f32(tweaks + kTweaksPickupRadiusOffset);
    return (std::isfinite(r) && r > 0.0f) ? r : kDefaultPickupRadius;
}

FloorRayHit raycast_static_floor(u32 col_world, u32 filter_group, u32 filter_mask,
                                 const ProbeSegment& seg) {
    if (!seg.valid || !col_world || !g_pickup_guard.fn_ray_test ||
        !g_pickup_guard.vtbl_closest_ray_cb || !ensure_ray_scratch()) {
        return {};
    }
    const u32 from_addr = g_pickup_guard.scratch_from;
    const u32 to_addr = g_pickup_guard.scratch_to;
    const u32 cb_addr = g_pickup_guard.scratch_cb;

    write_vec3(from_addr, seg.from);
    write_f32(from_addr + 12, 0.0f);
    write_vec3(to_addr, seg.to);
    write_f32(to_addr + 12, 0.0f);

    std::memset(mem::host(cb_addr), 0, kRayCbSize);
    mem::w32(cb_addr + 0x00, g_pickup_guard.vtbl_closest_ray_cb + 8);
    write_f32(cb_addr + 0x04, 1.0f);  // m_closestHitFraction
    mem::w32(cb_addr + 0x08, 0u);     // m_collisionObject
    mem::w32(cb_addr + 0x0c, filter_group);
    mem::w32(cb_addr + 0x10, filter_mask);
    mem::w32(cb_addr + 0x14, 0u);     // m_flags
    write_vec3(cb_addr + 0x18, seg.from);
    write_vec3(cb_addr + 0x28, seg.to);

    cpu::call(g_pickup_guard.fn_ray_test, {col_world, from_addr, to_addr, cb_addr});

    if (mem::r32(cb_addr + 0x08) == 0u) return {};
    return FloorRayHit{true, read_f32(cb_addr + 0x4c), read_f32(cb_addr + 0x3c)};
}

void move_pickup_and_zero_vel(u32 pickup, const Vec3& pos) {
    if (!pickup || !mem::range_mapped(pickup + kObjBodyOffset, 4)) return;
    const u32 body = mem::r32(pickup + kObjBodyOffset);
    if (!body || !mem::range_mapped(body + kBodyOriginOffset, 12)) return;
    write_vec3(body + kBodyOriginOffset, pos);
    if (mem::range_mapped(body + kBodyLinearVelOffset, 12)) {
        write_vec3(body + kBodyLinearVelOffset, Vec3{});
    }
    if (mem::range_mapped(body + kBodyAngularVelOffset, 12)) {
        write_vec3(body + kBodyAngularVelOffset, Vec3{});
    }
    if (g_pickup_guard.fn_register_movement) {
        cpu::call(g_pickup_guard.fn_register_movement, {pickup});
    }
}

void on_drop_pickup_entry(cpu::Ctx& c) {
    const u32 owner = c.arg(0);
    Vec3 pos{};
    if (read_game_object_origin(owner, pos)) {
        g_pickup_guard.have_owner_pos = true;
        g_pickup_guard.owner_pos = pos;
        g_pickup_guard.owner_tick = SDL_GetTicks();
    } else {
        g_pickup_guard.have_owner_pos = false;
    }
}

void on_pickup_spawn_arc(cpu::Ctx& c) {
    const u32 pickup = c.arg(0);
    if (!pickup || !mem::range_mapped(pickup + kPickupStateOffset, 4)) return;

    // Never interfere with floating zero-G pickups.
    if (g_pickup_guard.fn_is_zero_g &&
        (cpu::call(g_pickup_guard.fn_is_zero_g, {pickup}) & 0xffu) != 0u) {
        g_pickup_guard.have_owner_pos = false;
        return;
    }

    Vec3 pickup_pos{};
    if (!read_game_object_origin(pickup, pickup_pos)) {
        g_pickup_guard.have_owner_pos = false;
        return;
    }

    const u32 now = SDL_GetTicks();
    const bool has_owner = g_pickup_guard.have_owner_pos &&
                           (now - g_pickup_guard.owner_tick) <= kDropOwnerMaxAgeMs;
    const Vec3 owner_pos = g_pickup_guard.owner_pos;
    g_pickup_guard.have_owner_pos = false;

    const u32 world = mem::r32(pickup + kObjWorldOffset);
    if (!world || !mem::range_mapped(world + kWorldColWorldOffset, 4)) return;
    const u32 col_world = mem::r32(world + kWorldColWorldOffset);
    if (!col_world) return;

    const u32 col_group = mem::r32(pickup + kObjColGroupOffset);
    u32 floor_mask = mem::r32(pickup + kObjFloorRayMaskOffset);
    if (floor_mask == 0u) floor_mask = 1u;

    const float radius = read_pickup_radius();
    const float ref_y_b = has_owner ? owner_pos.y : pickup_pos.y;
    const FloorRayHit primary_hit = raycast_static_floor(
        col_world, col_group, floor_mask, compute_probe_segment(pickup_pos, pickup_pos.y, ref_y_b));

    FloorRayHit owner_hit{};
    if (!is_valid_floor_hit(primary_hit) && has_owner) {
        owner_hit = raycast_static_floor(
            col_world, col_group, floor_mask, compute_probe_segment(owner_pos, owner_pos.y, pickup_pos.y));
    }

    const SpawnFixDecision fix = decide_spawn_fix(
        pickup_pos, owner_pos, has_owner, radius, primary_hit, owner_hit);

    if (fix.adjusted) {
        move_pickup_and_zero_vel(pickup, fix.pos);
        LOGI("pickup drop: %s pickup 0x%x from (%.2f, %.2f, %.2f) to (%.2f, %.2f, %.2f) (floor=%.2f)",
             fix.relocated_to_owner ? "relocated" : "lifted", pickup,
             pickup_pos.x, pickup_pos.y, pickup_pos.z,
             fix.pos.x, fix.pos.y, fix.pos.z, fix.floor_y);
    }

    const Vec3 safe_pos = fix.has_floor ? fix.pos : pickup_pos;
    g_pickup_guard.tracker.track(pickup, safe_pos);
}

void on_bullet_step_rescue(cpu::Ctx&) {
    if (!g_pickup_guard.tracker.any_active()) return;

    for (std::size_t i = 0; i < kMaxTrackedPickups; ++i) {
        const auto entry = g_pickup_guard.tracker.entries()[i];
        if (!entry.active) continue;
        const u32 pickup = entry.pickup;
        if (!pickup || !mem::range_mapped(pickup, kPickupStateOffset + 4)) {
            g_pickup_guard.tracker.retire(pickup);
            continue;
        }
        // Verify it is still a live GameObjectPickup in State 0 (falling).
        if (g_pickup_guard.vtbl_pickup && mem::r32(pickup) != g_pickup_guard.vtbl_pickup + 8) {
            g_pickup_guard.tracker.retire(pickup);
            continue;
        }
        const u32 flags = mem::r32(pickup + kObjFlagsOffset);
        const u32 state = mem::r32(pickup + kPickupStateOffset);
        if ((flags & 1u) != 0u || state != 0u) {
            g_pickup_guard.tracker.retire(pickup);
            continue;
        }
        Vec3 cur{};
        if (!read_game_object_origin(pickup, cur)) {
            g_pickup_guard.tracker.retire(pickup);
            continue;
        }
        Vec3 rescue_pos{};
        if (g_pickup_guard.tracker.check_and_consume(i, cur.y, rescue_pos)) {
            move_pickup_and_zero_vel(pickup, rescue_pos);
            LOGI("pickup drop: rescued falling pickup 0x%x from y=%.2f back to (%.2f, %.2f, %.2f)",
                 pickup, cur.y, rescue_pos.x, rescue_pos.y, rescue_pos.z);
        }
    }
}

}  // namespace

void install() {
    // 1. Seal missing doorway floor collision triangle in env_mines.m3g (env_cor_door_right)
    const u32 fn_create_static = elf::find(
        "_ZN14PhysicsHelpers16createStaticMeshERKN5eastl6vectorIN4midp23ReferenceCountedPointerIN3m3g4MeshEEENS0_9allocatorEEEPKNS4_4NodeE");
    const u32 fn_bvh_ctor = elf::find(
        "_ZN22btBvhTriangleMeshShapeC1EP23btStridingMeshInterfaceaa");
    if (fn_create_static && fn_bvh_ctor &&
        cpu::hook_entry(fn_create_static, "PhysicsHelpers::createStaticMesh", on_create_static_mesh) &&
        cpu::hook_entry(fn_bvh_ctor, "btBvhTriangleMeshShape::ctor", on_bvh_triangle_mesh_ctor)) {
        LOGI("collision fix: mines doorway floor patch active");
    } else {
        LOGW("collision fix: static mesh hooks unavailable; mines doorway floor patch inactive");
    }

    // 2. Guard enemy-dropped GameObjectPickup spawns below the floor
    g_pickup_guard.fn_ray_test = elf::find(
        "_ZNK16btCollisionWorld7rayTestERK9btVector3S2_RNS_17RayResultCallbackE");
    g_pickup_guard.fn_is_zero_g = elf::find("_ZNK10GameObject20isInZeroGEnvironmentEv");
    g_pickup_guard.fn_register_movement = elf::find("_ZN10GameObject16registerMovementEv");
    g_pickup_guard.fn_tweaks_get = elf::find("_ZN6Tweaks3getEv");
    g_pickup_guard.vtbl_closest_ray_cb = elf::find(
        "_ZTVN16btCollisionWorld24ClosestRayResultCallbackE");
    g_pickup_guard.vtbl_pickup = elf::find("_ZTV16GameObjectPickup");

    const u32 fn_drop_pickup = elf::find("_ZN10GameObject10dropPickupEN4Item4TypeEa");
    const u32 fn_spawn_arc = elf::find("_ZN16GameObjectPickup10doSpawnArcEv");
    const u32 fn_step_sim = elf::find("_ZN23btDiscreteDynamicsWorld14stepSimulationEfif");

    if (fn_spawn_arc && g_pickup_guard.fn_ray_test && g_pickup_guard.vtbl_closest_ray_cb) {
        if (fn_drop_pickup) {
            cpu::hook_entry(fn_drop_pickup, "GameObject::dropPickup", on_drop_pickup_entry);
        }
        const bool ok_arc = cpu::hook_entry(
            fn_spawn_arc, "GameObjectPickup::doSpawnArc", on_pickup_spawn_arc);
        if (ok_arc && fn_step_sim) {
            cpu::hook_entry(fn_step_sim, "floor_drop_fixes::pickup_rescue", on_bullet_step_rescue);
        }
        if (ok_arc) {
            LOGI("pickup drop: floor-spawn guard and fall rescue active");
        }
    } else {
        LOGW("pickup drop: required symbols unavailable; floor-spawn guard inactive");
    }
}

}  // namespace floor_drop_fixes
