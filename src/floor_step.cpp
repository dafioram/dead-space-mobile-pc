#include "floor_step.h"

#include <cmath>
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
constexpr u32 kWorld = 0x10, kFlags = 0x48, kBody = 0x58, kFloorNormal = 0xf0, kCollisionGroup = 0x118, kFloorMask = 0x120;
constexpr u32 kGrounded = 0x40000, kNoFloor = 0x80000, kMoved = 0x100000;
constexpr u32 kBodyOrigin = 0x34;      // btRigidBody, its world transform's
constexpr u32 kWorldCollision = 0x0c;  // GameWorld -> btDynamicsWorld
constexpr u32 kTweaksRadius = 0x1c;    // Player: the capsule's radius
// btSphereShape
constexpr u32 kShapeType = 0x04, kShapeRadius = 0x1c, kShapeMargin = 0x2c, kSphereType = 8;
// btCollisionWorld::ClosestConvexResultCallback
constexpr u32 kResultFraction = 0x04, kResultGroup = 0x08, kResultMask = 0x0c, kResultFrom = 0x10, kResultTo = 0x20, kResultNormal = 0x30;

struct Functions {
    u32 snap = 0, sweep = 0, shape_init = 0, sphere_table = 0, result_table = 0, tweaks = 0, can_move = 0, zero_g = 0;
    bool ok() const { return snap && sweep && shape_init && sphere_table && result_table && tweaks && can_move && zero_g; }
} g_fn;

u32 g_shape = 0, g_from = 0, g_to = 0, g_result = 0;
bool g_inside = false;  // running the game's own snapToFloor

// The face the player is being turned to before the game's ray has reached it
struct Turn {
    bool on = false;
    objs::Vec3 normal{};
} g_turn;
u32 g_last_player = 0;
objs::Vec3 g_last{};  // where the last update left the player

void write(u32 at, objs::Vec3 v) { objs::wf(at, v.x), objs::wf(at + 4, v.y), objs::wf(at + 8, v.z), objs::wf(at + 12, 0); }
objs::Vec3 read(u32 at) { return {objs::rf(at), objs::rf(at + 4), objs::rf(at + 8)}; }
objs::Vec3 along(objs::Vec3 p, objs::Vec3 d, float t) { return {p.x + d.x * t, p.y + d.y * t, p.z + d.z * t}; }
float dot(objs::Vec3 a, objs::Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
objs::Vec3 minus(objs::Vec3 a, objs::Vec3 b) { return along(a, b, -1); }

void prepare() {
    if (g_shape) return;
    const u32 block = mem::heap_alloc(0x200, 16);
    std::memset(mem::host(block), 0, 0x200);
    g_shape = block, g_from = block + 0x80, g_to = block + 0xc0, g_result = block + 0x100;
    cpu::call(g_fn.shape_init, {g_shape});
    mem::w32(g_shape, g_fn.sphere_table + 8);
    mem::w32(g_shape + kShapeType, kSphereType);
}

// As snapToFloor does it with its own sphere: only what counts as floor for `object` is found. Goes against `up`; the normal of
// what is found stays in g_result.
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

// Zero-G: is it time to turn to the face the player walks towards? See turn_to().
void turn_early(u32 player, objs::Vec3 middle, objs::Vec3 up, float standing) {
    constexpr float kThin = 0.02f, kReach = 1.6f, kDiagonal = 0.70710678f;
    objs::Vec3 move = player == g_last_player ? minus(middle, g_last) : objs::Vec3{};
    move = along(move, up, -dot(move, up));
    const float moved = std::sqrt(dot(move, move));
    const bool moving = moved > 0.0005f && moved < 0.5f;  // more is a teleport
    move = moving ? objs::Vec3{move.x / moved, move.y / moved, move.z / moved} : objs::Vec3{};

    // Over, once the game's ray finds the face too
    if (moved >= 0.5f || player != g_last_player || dot(read(player + kFloorNormal), g_turn.normal) > kFlattest) g_turn.on = false;
    objs::Vec3 normal = g_turn.normal;
    if (!g_turn.on) {
        if (!moving) return;
        const objs::Vec3 back = {(up.x - move.x) * kDiagonal, (up.y - move.y) * kDiagonal, (up.z - move.z) * kDiagonal};
        if (!sweep(player, middle, back, kThin, kReach).hit) return;
        normal = read(g_result + kResultNormal);
    }
    const Found foot = sweep(player, middle, normal, kThin, standing + 0.2f);
    g_turn.on = turn_to({dot(normal, up), dot(normal, move), foot.travel + kThin, foot.hit && foot.normal_up > 0.98f}, standing, g_turn.on);
    if (!g_turn.on) return;
    g_turn.normal = normal;
    write(player + kFloorNormal, normal);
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
        break;
    }
    const objs::Vec3 middle = read(body + kBodyOrigin);
    if (cpu::call(g_fn.zero_g, {player}) & 0xffu)
        turn_early(player, middle, up, height * 0.5f);
    else
        g_turn.on = false;
    g_last_player = player, g_last = middle;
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
    g_fn.zero_g = elf::find("_ZNK10GameObject20isInZeroGEnvironmentEv");
    return g_fn.ok() && cpu::hook_entry(g_fn.snap, "GameObject::snapToFloor", on_snap);
}

}  // namespace floor_step
