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
#include "survival_mode.h"
#include "survival_mode_core.h"

namespace companion {
namespace {

constexpr u32 kMinPtr = 0x10000u;
constexpr u32 kWorldOffset = 0x10u, kWorldObjective = 0xf4u;
constexpr u32 kObjectiveDefinition = 0x08u, kDefinitionTextId = 0x3cu;
constexpr u32 kPlayerHealth = 0x25cu, kPlayerWeapons = 0x2d4u, kPlayerCurrentWeapon = 0x2e8u;
constexpr u32 kPlayerOxygenState = 0x34cu, kPlayerOxygen = 0x354u, kPlayerInventory = 0x530u;
constexpr u32 kInventoryNodes = 0x14u, kInventoryCredits = 0x18u;
constexpr u32 kWeaponOwned = 0x174u;
constexpr u32 kSlotAmmoPerClip = 0x1c4u, kSlotAmmoInClip = 0x1c8u, kSlotAmmoType = 0x1e4u;
constexpr u32 kStasisWeapon = 4u;
constexpr u32 kGuestStringSize = 0x18u;
constexpr int kMaxAmmo = 9999;

bool readable(u32 p, u32 size) { return p >= kMinPtr && mem::range_mapped(p, size); }

float as_float(u32 bits) {
    float f = 0;
    std::memcpy(&f, &bits, 4);
    return std::isfinite(f) ? f : 0.0f;
}

float call_float(u32 fn, u32 self) { return fn ? as_float(cpu::call(fn, {self})) : 0.0f; }

void append_utf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xc0 | (c >> 6));
        out += char(0x80 | (c & 0x3f));
    } else {
        out += char(0xe0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3f));
        out += char(0x80 | (c & 0x3f));
    }
}

// An eastl::basic_string<wchar_t> of the game (UTF-16, begin and end pointers).
std::string read_wstring(u32 at) {
    std::string out;
    if (!readable(at, 8)) return out;
    const u32 begin = mem::r32(at), end = mem::r32(at + 4);
    if (end <= begin || end - begin > 2048 || !readable(begin, end - begin)) return out;
    for (u32 p = begin; p + 1 < end; p += 2) {
        const char32_t c = mem::r16(p);
        if (!c) break;
        append_utf8(out, c == U'\n' ? U' ' : c);
    }
    return out;
}

// The game's text for an ID, in its language. Asked once per ID: the lookup allocates in the game.
const std::string& game_text(const std::string& id) {
    static std::string last_id, last_text;
    if (id == last_id) return last_text;
    last_id = id;
    last_text.clear();
    static const u32 fn_instance = elf::find("_ZN2im11TextManager11getInstanceEv");
    static const u32 fn_get = elf::find("_ZN2im11TextManager9getStringEPKc");
    static const u32 fn_free = elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE14DeallocateSelfEv");
    if (id.empty() || id.size() > 127 || !fn_instance || !fn_get || !fn_free) return last_text;
    static const u32 id_buffer = mem::data_alloc(128, 4), result = mem::data_alloc(kGuestStringSize, 4);
    for (std::size_t i = 0; i <= id.size(); ++i) mem::w8(id_buffer + u32(i), i < id.size() ? u8(id[i]) : u8(0));
    for (u32 i = 0; i < kGuestStringSize; i += 4) mem::w32(result + i, 0);
    const u32 manager = cpu::call(fn_instance, {});
    if (manager < kMinPtr) return last_text;
    cpu::call(fn_get, {result, manager, id_buffer});
    last_text = read_wstring(result);
    cpu::call(fn_free, {result});
    return last_text;
}

std::string objective_text(u32 world) {
    if (!readable(world, kWorldObjective + 4)) return {};
    const u32 objective = mem::r32(world + kWorldObjective);
    if (!readable(objective, kObjectiveDefinition + 4)) return {};
    const u32 definition = mem::r32(objective + kObjectiveDefinition);
    return readable(definition, kDefinitionTextId + 8) ? game_text(read_wstring(definition + kDefinitionTextId)) : "";
}

void read_weapons(u32 player, u32 inventory, State& out) {
    static const u32 fn_item_count = elf::find("_ZNK9Inventory12getItemCountEN4Item4TypeE");
    const auto clip_value = [](u32 weapon, u32 slot) { return std::clamp(int(guest::vcall(weapon, slot)), 0, kMaxAmmo); };
    for (u32 i = 0; i <= kStasisWeapon; ++i) {
        const u32 weapon = mem::r32(player + kPlayerWeapons + 4 * i);
        if (!readable(weapon, kWeaponOwned + 1) || !mem::r8(weapon + kWeaponOwned)) continue;
        const int clip = clip_value(weapon, kSlotAmmoInClip), size = clip_value(weapon, kSlotAmmoPerClip);
        if (i == kStasisWeapon) {
            out.stasis = clip;
            out.stasis_max = std::max(clip, size);
            continue;
        }
        WeaponState& w = out.weapons[i];
        w = {true, clip, std::max(clip, size), 0};
        if (fn_item_count && inventory) {
            w.reserve = std::clamp(int(cpu::call(fn_item_count, {inventory, guest::vcall(weapon, kSlotAmmoType)})), 0, kMaxAmmo);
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

void read_chapter(State& out) {
    const std::string level = patches::current_level();
    const int number = survival_core::unlocked_chapter_count(level, false);
    if (level.empty() || number < 1 || number > int(survival_core::kChapters.size())) return;
    out.chapter = "Chapter " + std::to_string(number);
    out.title = survival_core::kChapters[std::size_t(number - 1)].title;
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
        out.objective = objective_text(world);
        read_chapter(out);
    }
    out.map = read_map(player, world, out.survival.active ? out.survival.arena : patches::current_level());
    return out;
}

}  // namespace companion
