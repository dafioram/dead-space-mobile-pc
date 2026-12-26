#include "kinesis_hold.h"

#include <cmath>
#include <cstring>

#include "cpu.h"
#include "elf_loader.h"
#include "input.h"
#include "kinesis_hold_policy.h"
#include "log.h"
#include "memory.h"
#include "objects.h"

// GameObjectTelekinesable::onUpdate works out in every frame whether the object could be picked up (+0x21b): within
// 15 m, not behind the player, and four clear lines between the player, the hand, the point 2 m ahead where an object
// is held, and the object. GameObjectTelekinesisBeam::onUpdate asks the same of an object it already holds and lets go
// at the first "no". Turning past a wall puts the hold point into the wall, and a fast turn leaves the object behind
// the player for a moment: both drop an object that is in plain view.
//
// Here the answer is worked out again for a held object, just before the beam asks: it stays held unless it can no
// longer be held at all, is out of range, or has been left behind for a while: behind a wall or a door, or caught on
// something while the player went on. While the game itself would keep it, it is never let go of. Severed limbs have a
// flag of their own that turning never clears; they are left alone.
//
// The beam pushes the object towards the hold point. That is a solid body, but a steady push gets it through a wall, so a
// hold point behind a wall is moved to the player's side of it.
namespace kinesis_hold {
namespace {

constexpr u32 kObjectType = 0x28u, kObjectBody = 0x58u, kObjectCanPickUp = 0x21bu, kObjectUsable = 0x21cu, kObjectRangeSq = 0x224u;
constexpr u32 kTypePowerCell = 0x48u, kTypeRemovablePowerCell = 0x49u, kPowerCellDocked = 0x234u;
constexpr u32 kVtblIsTelekinesisable = 0x5cu;
constexpr u32 kBeamTarget = 0x174u, kBeamState = 0x1a8u, kBeamObjectSize = 0x1c0u;
constexpr u32 kBeamReaching = 1u, kBeamHolding = 3u;  // 2: pulling
// Collision groups that hide an object: the level (1, 2, 4) and doors, lockers and other fixtures (0x10). The game
// also counts enemies (0x80) and loose objects (0x800).
constexpr u32 kHidingGroups = 0x17u;
constexpr u32 kLevelGroups = 0x7u;
constexpr float kDockReach = 3.0f;   // a power cell this near a dock may be on its way in
constexpr float kHeadHeight = 0.7f;  // above the middle of the body
// An object is held about 1 m plus its size from the player. Up to here it is where it belongs, even if something thin,
// such as a railing, is in between; further away it is behind what hides it, on its way, or caught on something.
constexpr float kHoldReach = 1.5f;

u32 g_checks[3] = {};  // the isTelekinesisable functions that read kObjectCanPickUp
u32 g_is_visible = 0, g_points = 0, g_dock_vtable = 0;
HoldPolicy g_hold;

bool uses_pick_up_check(u32 object) {
    const u32 vtable = mem::r32(object);
    if (vtable < 0x10000u || !mem::range_mapped(vtable + kVtblIsTelekinesisable, 4)) return false;
    const u32 check = mem::r32(vtable + kVtblIsTelekinesisable);
    for (u32 known : g_checks)
        if (check == known) return true;
    return false;
}

// A removable power cell stays held when it slots into its dock, and is pulled out again once the hold point leaves the
// dock. The game's own check, which soon lets go of it there, is what makes it stay in.
bool docked(u32 object) {
    const u32 type = mem::r32(object + kObjectType);
    return (type == kTypePowerCell || type == kTypeRemovablePowerCell) &&
           mem::range_mapped(object + kPowerCellDocked, 1) && mem::r8(object + kPowerCellDocked) != 0;
}

// `reached`: how much of the line is clear, 0 to 1.
bool clear_line(const objs::Vec3& from, const objs::Vec3& to, u32 object, u32 groups = kHidingGroups, float* reached = nullptr) {
    const float points[9] = {from.x, from.y, from.z, 0, to.x, to.y, to.z, 0, 1};
    std::memcpy(mem::host(g_points), points, sizeof points);
    const bool clear = (cpu::call(g_is_visible, {input::world(), g_points, g_points + 16, g_points + 32, groups, object}) & 0xffu) != 0;
    if (reached) *reached = objs::rf(g_points + 32);
    return clear;
}

// Seen from the middle of the body, as the game does it, or from the head: a console or a railing hides nothing that is
// held above it.
bool in_view(u32 player, const objs::Vec3& from, const objs::Vec3& to, u32 object) {
    if (clear_line(from, to, object)) return true;
    const objs::Vec3 up = objs::up(player);
    return clear_line({from.x + up.x * kHeadHeight, from.y + up.y * kHeadHeight, from.z + up.z * kHeadHeight}, to, object);
}

void on_beam_update(cpu::Ctx& c) {
    const u32 beam = c.reg(0), object = mem::r32(beam + kBeamTarget), state = mem::r32(beam + kBeamState);
    const u32 player = input::player();
    // (kObjectUsable is 0 once the object is broken: the game's own answer stands)
    if (state < kBeamReaching || state > kBeamHolding || !object || !player || !input::world() ||
        !mem::range_mapped(object, kObjectRangeSq + 4) || !uses_pick_up_check(object) ||
        !mem::r8(object + kObjectUsable) || docked(object) || !mem::r32(object + kObjectBody) || !mem::r32(player + kObjectBody)) {
        g_hold.reset();
        return;
    }
    const objs::Vec3 from = objs::pos(player), to = objs::pos(object);
    const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    const float distance_sq = dx * dx + dy * dy + dz * dz, reach = kHoldReach + objs::rf(beam + kBeamObjectSize);
    const bool in_range = distance_sq <= objs::rf(object + kObjectRangeSq);
    // The object works out the game's own answer anew in every frame, so this is not what was written here before. While
    // the beam still reaches for the object, the object has no reason to move.
    const bool game_keeps = mem::r8(object + kObjectCanPickUp) != 0;
    using Place = HoldPolicy::Place;
    Place place = Place::with_player;
    if (in_range && !game_keeps && distance_sq > reach * reach) {
        if (!in_view(player, from, to, object)) place = Place::hidden;
        else if (state != kBeamReaching) place = Place::away;
    }
    const bool keep = g_hold.keep(object, int(c.reg(1)), in_range, place, {to.x, to.y, to.z});
    mem::w8(object + kObjectCanPickUp, keep ? 1 : 0);
}

bool near_dock(const objs::Vec3& at) {
    for (u32 o : objs::world_objects(input::world())) {
        if (mem::r32(o) != g_dock_vtable) continue;
        const objs::Vec3 dock = objs::pos(o);
        const float dx = dock.x - at.x, dy = dock.y - at.y, dz = dock.z - at.z;
        if (dx * dx + dy * dy + dz * dz < kDockReach * kDockReach) return true;
    }
    return false;
}

// GameObject::aiMoveTowardsWithNudge(ms, speed, target), which only the beam calls: r0 object, r3 hold point.
void on_push(cpu::Ctx& c) {
    const u32 object = c.reg(0), player = input::player();
    if (!object || !player || !input::world() || !uses_pick_up_check(object) || !mem::r32(player + kObjectBody)) return;
    const u32 target = c.reg(3);
    const objs::Vec3 to{objs::rf(target), objs::rf(target + 4), objs::rf(target + 8)};
    // From the player at the height of the hold point, so that the object keeps its height.
    objs::Vec3 from = objs::pos(player);
    const objs::Vec3 up = objs::up(player);
    const float above = (to.x - from.x) * up.x + (to.y - from.y) * up.y + (to.z - from.z) * up.z;
    from = {from.x + up.x * above, from.y + up.y * above, from.z + up.z * above};
    const float d[3] = {to.x - from.x, to.y - from.y, to.z - from.z};
    const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float reached = 1;
    if (length < 0.01f || clear_line(from, to, object, kHidingGroups, &reached)) return;
    // A power cell has to get into its dock, which is a fixture.
    const u32 type = mem::r32(object + kObjectType);
    if ((type == kTypePowerCell || type == kTypeRemovablePowerCell) && near_dock(to) &&
        clear_line(from, to, object, kLevelGroups, &reached))
        return;
    const objs::Box box = objs::bounds(object);
    const float half = (std::fabs(d[0]) * (box.hi.x - box.lo.x) + std::fabs(d[1]) * (box.hi.y - box.lo.y) +
                        std::fabs(d[2]) * (box.hi.z - box.lo.z)) / (2 * length);
    const float part = stop_before_wall(length, reached, half) / length;
    const float moved[4] = {from.x + d[0] * part, from.y + d[1] * part, from.z + d[2] * part, 0};
    std::memcpy(mem::host(g_points + 48), moved, sizeof moved);
    c.set_reg(3, g_points + 48);
}

}  // namespace

bool install() {
    const u32 update = elf::find("_ZN25GameObjectTelekinesisBeam8onUpdateEi");
    g_is_visible = elf::find("_ZNK9GameWorld14isPointVisibleERK9btVector3S2_PfsP10GameObject");
    const u32 push = elf::find("_ZN10GameObject22aiMoveTowardsWithNudgeEifRK9btVector3");
    g_checks[0] = elf::find("_ZNK23GameObjectTelekinesable17isTelekinesisableEv");
    g_checks[1] = elf::find("_ZNK19GameObjectExplosive17isTelekinesisableEv");
    g_checks[2] = elf::find("_ZNK18GameObjectStompBox17isTelekinesisableEv");
    g_dock_vtable = elf::find("_ZTV23GameObjectPowerCellDock");
    if (g_dock_vtable) g_dock_vtable += 8;  // (objects point past its header)
    const struct {
        u32 address, offset, word;
    } guards[] = {
        {update, 0x1a0ba0, 0xe92d40f0},      // PUSH
        {update, 0x1a0be0, 0xe59431a8},      // LDR r3, [r4, #0x1a8]   beam state
        {update, 0x1a0c1c, 0xe5943174},      // LDR r3, [r4, #0x174]   object
        {update, 0x1a0c2c, 0xe593f05c},      // LDR pc, [r3, #0x5c]    isTelekinesisable
        {update, 0x1a0e60, 0xe2843f63},      // ADD r3, r4, #0x18c     hold point
        {push, 0x17b51c, 0xe92d4070},        // PUSH
        {g_checks[0], 0x130500, 0xe5d0021b},  // LDRB r0, [r0, #0x21b]
        {g_checks[1], 0x1255d4, 0xe5d0021b},
        {g_checks[2], 0x133bb0, 0xe5d0021b},
        {g_is_visible, 0x21c7d4, 0xe92d47f0},  // PUSH
    };
    for (const auto& g : guards) {
        const u32 at = mem::ELF_BASE + g.offset;
        if (!g.address || !mem::range_mapped(at, 4) || mem::r32(at) != g.word) {
            LOGW("kinesis hold: unsupported library (+%x); objects are dropped as in the original game", g.offset);
            return false;
        }
    }
    g_points = mem::heap_alloc(64, 16);
    // (the push first: without it a held object could end up behind a wall)
    if (!cpu::hook_entry(push, "GameObject::aiMoveTowardsWithNudge", on_push) ||
        !cpu::hook_entry(update, "GameObjectTelekinesisBeam::onUpdate", on_beam_update)) {
        LOGW("kinesis hold: could not hook the beam");
        return false;
    }
    LOGI("kinesis hold: held objects stay held while turning");
    return true;
}

}  // namespace kinesis_hold
