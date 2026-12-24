#include "companion_state.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "companion_map_reader.h"
#include "cpu.h"
#include "elf_loader.h"
#include "game_patches.h"
#include "guest_util.h"
#include "input.h"
#include "memory.h"
#include "objects.h"
#include "story_info.h"
#include "survival_mode.h"

namespace companion {
namespace {

constexpr u32 kMinPtr = 0x10000u;
constexpr u32 kWorldOffset = 0x10u, kWorldObjective = 0xf4u;
constexpr u32 kPlayerHealth = 0x25cu, kPlayerWeapons = 0x2d4u, kPlayerCurrentWeapon = 0x2e8u;
constexpr u32 kPlayerOxygenState = 0x34cu, kPlayerOxygen = 0x354u, kPlayerInventory = 0x530u;
constexpr u32 kInventoryNodes = 0x14u, kInventoryCredits = 0x18u;
constexpr u32 kWeaponOwned = 0x174u;
constexpr u32 kSlotAmmoPerClip = 0x1c4u, kSlotAmmoInClip = 0x1c8u, kSlotAmmoType = 0x1e4u;
constexpr u32 kStasisWeapon = 4u;
constexpr int kMaxAmmo = 9999;

bool readable(u32 p, u32 size) { return p >= kMinPtr && mem::range_mapped(p, size); }

float as_float(u32 bits) {
    float f = 0;
    std::memcpy(&f, &bits, 4);
    return std::isfinite(f) ? f : 0.0f;
}

float call_float(u32 fn, u32 self) { return fn ? as_float(cpu::call(fn, {self})) : 0.0f; }

void read_weapons(u32 player, u32 inventory, State& out) {
    static const u32 fn_item_count = elf::find("_ZNK9Inventory12getItemCountEN4Item4TypeE");
    static const u32 fn_stacks = elf::find("_ZNK18GameObjectPlayable19getAmmoMaxItemCountEN4Item4TypeE");
    static const u32 fn_stack_size = elf::find("_ZN4Item20getInventoryQuantityENS_4TypeE");
    const auto clip_value = [](u32 weapon, u32 slot) { return std::clamp(int(guest::vcall(weapon, slot)), 0, kMaxAmmo); };
    for (u32 i = 0; i <= kStasisWeapon; ++i) {
        const u32 weapon = mem::r32(player + kPlayerWeapons + 4 * i);
        if (!readable(weapon, kWeaponOwned + 1) || !mem::r8(weapon + kWeaponOwned)) continue;
        const int clip = clip_value(weapon, kSlotAmmoInClip), size = clip_value(weapon, kSlotAmmoPerClip);
        if (i == kStasisWeapon) {
            out.stasis = clip;
            out.stasis_max = std::max(clip, size);
            // The gauge on the back of the RIG shows the same.
            static const u32 fn_level = elf::find("_ZNK12WeaponStasis14getStasisLevelEv");
            if (clip < size) out.stasis_recharged = recharged_part(call_float(fn_level, weapon), clip, size);
            continue;
        }
        WeaponState& w = out.weapons[i];
        w = {true, clip, std::max(clip, size)};
        const u32 ammo = guest::vcall(weapon, kSlotAmmoType);
        if (fn_item_count && inventory) w.reserve = std::clamp(int(cpu::call(fn_item_count, {inventory, ammo})), 0, kMaxAmmo);
        // One stack, and another for each capacity upgrade.
        if (fn_stacks && fn_stack_size) {
            const int stacks = std::clamp(int(cpu::call(fn_stacks, {player, ammo})), 0, kMaxAmmo);
            w.reserve_max = std::min(stacks * std::clamp(int(cpu::call(fn_stack_size, {ammo})), 0, kMaxAmmo), kMaxAmmo);
        }
    }
    const u32 current = mem::r32(player + kPlayerCurrentWeapon);
    out.current_weapon = current < out.weapons.size() ? int(current) : -1;
}

float nearest_oxygen_station(u32 player, u32 world) {
    const objs::Vec3 p = objs::pos(player);
    float best = -1.0f;
    for (const u32 object : objs::world_objects(world)) {
        if (objs::class_name(object) != "GameObjectO2") continue;
        const objs::Vec3 q = objs::pos(object);
        const float d = std::sqrt((q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y) + (q.z - p.z) * (q.z - p.z));
        if (best < 0 || d < best) best = d;
    }
    return best;
}

}  // namespace

State read_state() {
    State out;
    const u32 player = input::player();
    if (!readable(player, kPlayerInventory + 4)) return out;
    static const u32 fn_health_max = elf::find("_ZNK18GameObjectPlayable12getHealthMaxEv");
    static const u32 fn_oxygen_max = elf::find("_ZNK18GameObjectPlayable8getO2MaxEv");
    out.playing = true;
    out.health_max = call_float(fn_health_max, player);
    out.health = std::clamp(as_float(mem::r32(player + kPlayerHealth)), 0.0f, std::max(0.0f, out.health_max));
    out.oxygen_max = call_float(fn_oxygen_max, player);
    out.oxygen = std::clamp(as_float(mem::r32(player + kPlayerOxygen)), 0.0f, std::max(0.0f, out.oxygen_max));
    out.oxygen_in_use = mem::r32(player + kPlayerOxygenState) != 0;
    const u32 world = mem::r32(player + kWorldOffset);
    if (out.oxygen_in_use && readable(world, kWorldObjective + 4)) out.oxygen_station_m = nearest_oxygen_station(player, world);
    const u32 inventory = mem::r32(player + kPlayerInventory);
    if (readable(inventory, kInventoryCredits + 4)) {
        out.nodes = int(mem::r32(inventory + kInventoryNodes));
        out.credits = int(mem::r32(inventory + kInventoryCredits));
        read_weapons(player, inventory, out);
    }
    out.survival = survival::companion_state();
    if (!out.survival.active) {
        out.objective = story::objective(world);
        const story::Chapter chapter = story::chapter();
        out.chapter = chapter.number;
        out.title = chapter.title;
    }
    out.map = read_map(player, world, out.survival.active ? out.survival.arena : patches::current_level());
    return out;
}

}  // namespace companion
