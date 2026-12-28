#include "ripper_blade.h"

#include <cstring>

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"
#include "objects.h"
#include "ripper_blade_policy.h"

namespace ripper_blade {
namespace {

constexpr u32 kWorld = 0x10, kBlade = 0x24c;  // WeaponRipper; the blade's position
constexpr u32 kBladeBytes = 0x24;             // and up to its time since it touched something (+0x26c), all that an update changes
constexpr u32 kTweaksRadius = 0xa40;
constexpr u32 kResultMask = 0x0c;  // btCollisionWorld::ConvexResultCallback
// The level (1, 2, 4) and doors, lockers and other fixtures (0x10)
constexpr u32 kLevelGroups = 0x17;

u32 g_update = 0, g_is_visible = 0, g_tweaks = 0, g_points = 0;
bool g_inside = false;      // running the game's own update
bool g_level_only = false;  // and only the level is in the blade's way

objs::Vec3 read(u32 at) { return {objs::rf(at), objs::rf(at + 4), objs::rf(at + 8)}; }

bool clear_of_level(u32 world, const objs::Vec3& from, const objs::Vec3& to) {
    const float points[8] = {from.x, from.y, from.z, 0, to.x, to.y, to.z, 0};
    std::memcpy(mem::host(g_points), points, sizeof points);
    return (cpu::call(g_is_visible, {world, g_points, g_points + 16, 0u, kLevelGroups, 0u}) & 0xffu) != 0;
}

// btCollisionWorld::convexSweepTest(shape, from, to, result, float)
void on_sweep(cpu::Ctx& c) {
    if (!g_level_only) return;
    const u32 mask = c.arg(4) + kResultMask;
    mem::w32(mask, mem::r32(mask) & kLevelGroups);
}

// WeaponRipper::updateBlade(int ms), which runs only while the blade is out
void on_update(cpu::Ctx& c) {
    const u32 weapon = c.reg(0), ms = c.reg(1);
    if (g_inside || !weapon) return;
    const u32 world = mem::r32(weapon + kWorld), at = weapon + kBlade;
    if (!world) return;
    unsigned char state[kBladeBytes];
    std::memcpy(state, mem::host(at), sizeof state);
    const objs::Vec3 before = read(at);
    g_inside = true;
    cpu::call(g_update, {weapon, ms});
    const float radius = objs::rf(cpu::call(g_tweaks, {}) + kTweaksRadius);
    if (pressed_into_level(before, read(at), radius, [&](const objs::Vec3& a, const objs::Vec3& b) { return clear_of_level(world, a, b); })) {
        std::memcpy(mem::host(at), state, sizeof state);
        g_level_only = true;
        cpu::call(g_update, {weapon, ms});
        g_level_only = false;
    }
    g_inside = false;
    cpu::skip_function(c, 0);
}

}  // namespace

bool install() {
    g_update = elf::find("_ZN12WeaponRipper11updateBladeEi");
    g_is_visible = elf::find("_ZNK9GameWorld14isPointVisibleERK9btVector3S2_PfsP10GameObject");
    g_tweaks = elf::find("_ZN6Tweaks3getEv");
    const u32 sweep = elf::find("_ZNK16btCollisionWorld15convexSweepTestEPK13btConvexShapeRK11btTransformS5_RNS_20ConvexResultCallbackEf");
    if (!g_update || !g_is_visible || !g_tweaks || !sweep) return false;
    const struct {
        u32 address, offset, word;
    } guards[] = {
        {g_update, 0, 0xe92d4ff0},      // PUSH
        {g_update, 0x18, 0xedd07a93},   // VLDR s15, [r0, #0x24c]   the blade's position
        {g_update, 0x150, 0xe58de01c},  // STR lr, [sp, #0x1c]      what is in its way (the result is at sp + 0x10)
        {g_update, 0x298, 0xeb008f76},  // BL GameWorld::isPointVisible
        {g_update, 0x2ac, 0xe885000f},  // STM r5, {r0-r3}          the position it is pushed to
        {g_is_visible, 4, 0xe92d47f0},  // PUSH
    };
    for (const auto& g : guards)
        if (!mem::range_mapped(g.address + g.offset, 4) || mem::r32(g.address + g.offset) != g.word) return false;
    g_points = mem::heap_alloc(32, 16);
    return cpu::hook_entry(sweep, "btCollisionWorld::convexSweepTest", on_sweep) &&
           cpu::hook_entry(g_update, "WeaponRipper::updateBlade", on_update);
}

}  // namespace ripper_blade
