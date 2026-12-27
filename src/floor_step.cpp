#include "floor_step.h"

#include <cstring>

#include "cpu.h"
#include "elf_loader.h"
#include "floor_step_policy.h"
#include "input.h"
#include "memory.h"
#include "objects.h"

namespace floor_step {
namespace {

// GameObject
constexpr u32 kWorld = 0x10, kFlags = 0x48, kBody = 0x58, kCollisionGroup = 0x118, kFloorMask = 0x120;
constexpr u32 kGrounded = 0x40000, kNoFloor = 0x80000, kMoved = 0x100000;
constexpr u32 kBodyOrigin = 0x34;      // btRigidBody, its world transform's
constexpr u32 kWorldCollision = 0x0c;  // GameWorld -> btDynamicsWorld
constexpr u32 kTweaksRadius = 0x1c;    // Player: the capsule's radius
// btSphereShape
constexpr u32 kShapeType = 0x04, kShapeRadius = 0x1c, kShapeMargin = 0x2c, kSphereType = 8;
// btCollisionWorld::ClosestConvexResultCallback
constexpr u32 kResultFraction = 0x04, kResultGroup = 0x08, kResultMask = 0x0c, kResultFrom = 0x10, kResultTo = 0x20, kResultNormal = 0x30;

struct Functions {
    u32 snap = 0, sweep = 0, shape_init = 0, sphere_table = 0, result_table = 0, tweaks = 0, can_move = 0;
    bool ok() const { return snap && sweep && shape_init && sphere_table && result_table && tweaks && can_move; }
} g_fn;

u32 g_shape = 0, g_from = 0, g_to = 0, g_result = 0;
bool g_inside = false;  // running the game's own snapToFloor

void write(u32 at, objs::Vec3 v) { objs::wf(at, v.x), objs::wf(at + 4, v.y), objs::wf(at + 8, v.z), objs::wf(at + 12, 0); }
objs::Vec3 read(u32 at) { return {objs::rf(at), objs::rf(at + 4), objs::rf(at + 8)}; }
objs::Vec3 along(objs::Vec3 p, objs::Vec3 d, float t) { return {p.x + d.x * t, p.y + d.y * t, p.z + d.z * t}; }
float dot(objs::Vec3 a, objs::Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void prepare() {
    if (g_shape) return;
    const u32 block = mem::heap_alloc(0x200, 16);
    std::memset(mem::host(block), 0, 0x200);
    g_shape = block, g_from = block + 0x80, g_to = block + 0xc0, g_result = block + 0x100;
    cpu::call(g_fn.shape_init, {g_shape});
    mem::w32(g_shape, g_fn.sphere_table + 8);
    mem::w32(g_shape + kShapeType, kSphereType);
}

// As snapToFloor does it with its own sphere: only what counts as floor for `object` is found.
Found sweep(u32 object, objs::Vec3 from, objs::Vec3 up, float radius, float distance) {
    const objs::Vec3 to = along(from, up, -distance);
    objs::wf(g_shape + kShapeRadius, radius), objs::wf(g_shape + kShapeMargin, radius);
    for (const auto& [transform, origin] : {std::pair{g_from, from}, std::pair{g_to, to}}) {
        std::memset(mem::host(transform), 0, 64);
        for (u32 i = 0; i < 3; ++i) objs::wf(transform + i * 20, 1);
        write(transform + 48, origin);
    }
    std::memset(mem::host(g_result), 0, 0x60);
    mem::w32(g_result, g_fn.result_table + 8);
    objs::wf(g_result + kResultFraction, 1);
    mem::w32(g_result + kResultGroup, mem::r32(object + kCollisionGroup));
    mem::w32(g_result + kResultMask, mem::r32(object + kFloorMask));
    write(g_result + kResultFrom, from), write(g_result + kResultTo, to);
    cpu::call(g_fn.sweep, {mem::r32(mem::r32(object + kWorld) + kWorldCollision), g_shape, g_from, g_to, g_result, 0u});
    const float fraction = objs::rf(g_result + kResultFraction);
    return {fraction < 1, fraction * distance, dot(read(g_result + kResultNormal), up)};
}

// GameObject::snapToFloor(float height, float radius, bool sphere)
void on_snap(cpu::Ctx& c) {
    const u32 player = c.reg(0);
    if (g_inside || !player || player != input::player() || c.reg(3) != 0) return;
    const u32 flags = mem::r32(player + kFlags), body = mem::r32(player + kBody);
    // Nothing to do for the game either, or it is not the player who moves (a grab, a jump, a cutscene).
    if ((flags & kNoFloor) || (!(flags & kMoved) && (flags & kGrounded)) || !body || !mem::r32(player + kWorld)) return;
    if (!(cpu::call(g_fn.can_move, {player}) & 0xffu)) return;

    const u32 height_bits = c.reg(1), radius_bits = c.reg(2);
    const objs::Vec3 before = read(body + kBodyOrigin), up = objs::up(player);
    g_inside = true;
    cpu::call(g_fn.snap, {player, height_bits, radius_bits, 0u});
    g_inside = false;
    cpu::skip_function(c, 0);
    if (!(mem::r32(player + kFlags) & kGrounded)) return;

    float height = 0;
    std::memcpy(&height, &height_bits, 4);
    const float radius = objs::rf(cpu::call(g_fn.tweaks, {}) + kTweaksRadius);
    if (!(radius > 0.1f && radius < 1.0f && height > 2 * radius && height < 4.0f)) return;
    const objs::Vec3 after = read(body + kBodyOrigin);  // half its height above the floor
    const float floor = height * 0.5f + dot({before.x - after.x, before.y - after.y, before.z - after.z}, up);
    prepare();
    for (const float grow : kProbeGrow) {
        const Raise r = raise(sweep(player, before, up, radius + grow, floor), radius + grow, floor);
        if (r.wall) continue;
        if (r.height > 0) write(body + kBodyOrigin, along(after, up, r.height));
        return;
    }
}

}  // namespace

bool install() {
    g_fn.snap = elf::find("_ZN10GameObject11snapToFloorEffa");
    g_fn.sweep = elf::find("_ZNK16btCollisionWorld15convexSweepTestEPK13btConvexShapeRK11btTransformS5_RNS_20ConvexResultCallbackEf");
    g_fn.shape_init = elf::find("_ZN21btConvexInternalShapeC2Ev");
    g_fn.sphere_table = elf::find("_ZTV13btSphereShape");
    g_fn.result_table = elf::find("_ZTVN16btCollisionWorld27ClosestConvexResultCallbackE");
    g_fn.tweaks = elf::find("_ZN6Tweaks3getEv");
    g_fn.can_move = elf::find("_ZNK18GameObjectPlayable17canChangePositionEv");
    return g_fn.ok() && cpu::hook_entry(g_fn.snap, "GameObject::snapToFloor", on_snap);
}

}  // namespace floor_step
