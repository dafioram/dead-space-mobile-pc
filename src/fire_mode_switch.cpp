#include "fire_mode_switch.h"

#include "cpu.h"
#include "elf_loader.h"
#include "fire_mode_switch_policy.h"
#include "memory.h"

namespace fire_mode_switch {
namespace {

constexpr u32 kModel = 0x4c, kModelAnimation = 0x18;   // Weapon
constexpr u32 kState = 0x240, kAltMode = 0x248;        // WeaponRipper, WeaponLineGun
constexpr u32 kIdle = 0, kSwitching = 5;               // states; the second is the Ripper's
constexpr u32 kAnimationFlags = 0x2c, kBackwards = 4;  // AnimPlayer3D
constexpr u32 kNotNow = 3;                             // onTryFire: no shot, and not for want of ammo

u32 g_set_reverse = 0;
u32 g_turned = 0;  // the Ripper while its animation runs backwards
LineGunSwitch g_line_gun;

u32 animation_of(u32 gun) {
    const u32 model = mem::r32(gun + kModel);
    return model ? mem::r32(model + kModelAnimation) : 0;
}

// WeaponRipper::onTilt(), which does nothing unless the gun is idle
void on_ripper_tilt(cpu::Ctx& c) {
    const u32 gun = c.reg(0);
    if (!gun || mem::r32(gun + kState) != kSwitching) return;
    const u32 animation = animation_of(gun);
    if (!animation) return;
    const bool backwards = (mem::r32(animation + kAnimationFlags) & kBackwards) == 0;
    cpu::call(g_set_reverse, {animation, backwards});
    g_turned = backwards ? gun : 0;
    mem::w8(gun + kAltMode, mem::r8(gun + kAltMode) ? 0 : 1);
    cpu::skip_function(c, 0);
}

// WeaponLineGun::onTilt()
void on_line_gun_tilt(cpu::Ctx& c) {
    if (const u32 gun = c.reg(0); gun && mem::r32(gun + kState) == kIdle) g_line_gun.alt_fire(gun);
}

// WeaponRipper::onTryFire() and WeaponLineGun::onTryFire()
void on_ripper_fire(cpu::Ctx& c) {
    if (const u32 gun = c.reg(0); gun && mem::r32(gun + kState) == kSwitching) cpu::skip_function(c, kNotNow);
}
void on_line_gun_fire(cpu::Ctx& c) {
    if (g_line_gun.running(c.reg(0))) cpu::skip_function(c, kNotNow);
}

// Weapon::setAnim(name, int): what comes next would run backwards too
void on_set_animation(cpu::Ctx& c) {
    const u32 gun = c.reg(0);
    g_line_gun.animation(gun);
    if (!g_turned || gun != g_turned) return;
    g_turned = 0;
    if (const u32 animation = animation_of(gun)) cpu::call(g_set_reverse, {animation, 0});
}

}  // namespace

bool install() {
    const u32 ripper_tilt = elf::find("_ZN12WeaponRipper6onTiltEv"), set_animation = elf::find("_ZN6Weapon7setAnimEPKwi");
    const u32 line_gun_tilt = elf::find("_ZN13WeaponLineGun6onTiltEv");
    const u32 ripper_fire = elf::find("_ZN12WeaponRipper9onTryFireEv"), line_gun_fire = elf::find("_ZN13WeaponLineGun9onTryFireEv");
    g_set_reverse = elf::find("_ZN12AnimPlayer3D10setReverseEa");
    if (!ripper_tilt || !line_gun_tilt || !ripper_fire || !line_gun_fire || !set_animation || !g_set_reverse) return false;
    const struct {
        u32 address, offset, word;
    } guards[] = {
        {ripper_tilt, 0, 0xe5902240},       // LDR r2, [r0, #0x240]    the gun's state
        {ripper_tilt, 0xc, 0xe5d02248},     // LDRB r2, [r0, #0x248]   its mode
        {line_gun_tilt, 4, 0xe5901240},     // LDR r1, [r0, #0x240]
        {ripper_fire, 0x34, 0x03a00003},    // MOVEQ r0, #3            no shot
        {line_gun_fire, 0x34, 0x03a00003},
        {set_animation, 0x14, 0xe590604c},  // LDR r6, [r0, #0x4c]     its model
        {set_animation, 0x30, 0x15966018},  // LDRNE r6, [r6, #0x18]   and the animation of that
        {g_set_reverse, 0, 0xe590302c},     // LDR r3, [r0, #0x2c]     its flags
        {g_set_reverse, 8, 0x13833004},     // ORRNE r3, r3, #4        backwards
    };
    for (const auto& g : guards)
        if (!mem::range_mapped(g.address + g.offset, 4) || mem::r32(g.address + g.offset) != g.word) return false;
    return cpu::hook_entry(set_animation, "Weapon::setAnim", on_set_animation) &&
           cpu::hook_entry(ripper_tilt, "WeaponRipper::onTilt", on_ripper_tilt) &&
           cpu::hook_entry(line_gun_tilt, "WeaponLineGun::onTilt", on_line_gun_tilt) &&
           cpu::hook_entry(ripper_fire, "WeaponRipper::onTryFire", on_ripper_fire) &&
           cpu::hook_entry(line_gun_fire, "WeaponLineGun::onTryFire", on_line_gun_fire);
}

}  // namespace fire_mode_switch
