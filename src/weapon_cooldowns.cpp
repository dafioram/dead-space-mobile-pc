#include "weapon_cooldowns.h"

#include "cpu.h"
#include "elf_loader.h"
#include "memory.h"
#include "weapon_cooldowns_policy.h"

namespace weapon_cooldowns {
namespace {

constexpr u32 kCurrentWeapon = 0x2e8, kCooldown = 0x2f4;  // GameObjectPlayable

Cooldowns g_cooldowns;
u32 g_player = 0;

void step(u32 player, int ms) {
    if (!player) return;
    if (player != g_player) g_cooldowns.reset(), g_player = player;
    const int before = int(mem::r32(player + kCooldown));
    const int now = g_cooldowns.step(mem::r32(player + kCurrentWeapon), before, ms);
    if (now != before) mem::w32(player + kCooldown, u32(now));
}

// GameObjectPlayable::onUpdate(int ms): the timer is counted down in it, also if the gun is changed in the same update.
void on_update(cpu::Ctx& c) { step(c.reg(0), int(c.reg(1))); }
// GameObjectPlayable::onEvent, where a shot is refused while the timer runs: the gun may have been changed just before.
void on_event(cpu::Ctx& c) { step(c.reg(0), 0); }
// A new player, at the start of a level or from a checkpoint, may be where the one before was.
void on_created(cpu::Ctx&) { g_player = 0; }

}  // namespace

bool install() {
    const u32 update = elf::find("_ZN18GameObjectPlayable8onUpdateEi"), event = elf::find("_ZN18GameObjectPlayable7onEventERKN2im5EventE"),
              created = elf::find("_ZN18GameObjectPlayableC1EP9GameWorldN10GameObject4TypeE");
    if (!update || !event || !created) return false;
    const struct {
        u32 offset, word;
    } guards[] = {
        {0x19ba54, 0xe59422f4},  // LDR r2, [r4, #0x2f4]    counted down
        {0x19ba5c, 0xe0652002},  // RSB r2, r5, r2
        {0x19ba64, 0xe58422f4},  // STR r2, [r4, #0x2f4]
        {0x19b6c4, 0xe59432f4},  // LDR r3, [r4, #0x2f4]    a shot is refused
        {0x192e30, 0xedc47abd},  // VSTR s15, [r4, #0x2f4]  set after a shot
        {0x192ee0, 0xedc47abd},  //                         and after a secondary one
        {0x18bf30, 0xe58462e8},  // STR r6, [r4, #0x2e8]    the gun in hand
    };
    for (const auto& g : guards)
        if (!mem::range_mapped(mem::ELF_BASE + g.offset, 4) || mem::r32(mem::ELF_BASE + g.offset) != g.word) return false;
    return cpu::hook_entry(created, "GameObjectPlayable::GameObjectPlayable", on_created) &&
           cpu::hook_entry(event, "GameObjectPlayable::onEvent", on_event) &&
           cpu::hook_entry(update, "GameObjectPlayable::onUpdate", on_update);
}

}  // namespace weapon_cooldowns
