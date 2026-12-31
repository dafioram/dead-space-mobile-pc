#include "zero_g_jump.h"

#include <cstring>

#include "cpu.h"
#include "elf_loader.h"
#include "high_fps_physics.h"
#include "memory.h"

namespace zero_g_jump {
namespace {

constexpr u32 kWalk = 0x1bc;          // GameObjectPlayable: where the player walks to, a btVector3
constexpr u32 kBodyVelocity = 0x130;  // btRigidBody
constexpr u32 kVector = 16;

void stop(u32 vector) {
    if (mem::range_mapped(vector, kVector)) std::memset(mem::host(vector), 0, kVector);
}

void stop_body(u32 player) {
    if (!mem::range_mapped(player + high_fps_physics::kPlayerBodyOffset, 4)) return;
    if (const u32 body = mem::r32(player + high_fps_physics::kPlayerBodyOffset)) stop(body + kBodyVelocity);
}

// GameObjectPlayable::stateTransitionJumping(JumpState). While the player jumps the game takes no new walking, and it goes
// on from the keys once the player has landed.
void on_jump_state(cpu::Ctx& c) {
    const u32 player = c.reg(0);
    if (!player || c.reg(1) != high_fps_physics::kJumpStateTakeoff) return;
    stop(player + kWalk);
    stop_body(player);
}

// GameObjectPlayable::updateJumping(int): a wall may push the body out of itself, but not set it going.
void on_jump_update(cpu::Ctx& c) {
    const u32 player = c.reg(0), state = player + high_fps_physics::kPlayerJumpStateOffset;
    if (player && mem::range_mapped(state, 4) && mem::r32(state) == high_fps_physics::kJumpStateTakeoff) stop_body(player);
}

bool code_is_known() {
    constexpr struct {
        u32 offset, word;
    } kGuards[] = {
        {0x194a70, 0xe5841494},  // STR r1, [r4, #0x494]   stateTransitionJumping: the new state
        {0x192ae4, 0xe3a01001},  // MOV r1, #1             stateTransition starts a jump
        {0x192ae8, 0xeb0007d8},  // BL stateTransitionJumping
        {0x188b2c, 0xedc47a6f},  // VSTR s15, [r4, #0x1bc] clearMovement
        {0x82c84, 0xe28cce13},   // ADD ip, ip, #0x130     GameObject::setVel
    };
    for (const auto& g : kGuards)
        if (!mem::range_mapped(mem::ELF_BASE + g.offset, 4) || mem::r32(mem::ELF_BASE + g.offset) != g.word) return false;
    return true;
}

}  // namespace

bool install() {
    const u32 jump_state = elf::find("_ZN18GameObjectPlayable22stateTransitionJumpingENS_9JumpStateE");
    const u32 jump_update = elf::find("_ZN18GameObjectPlayable13updateJumpingEi");
    return jump_state && jump_update && code_is_known() &&
           cpu::hook_entry(jump_state, "GameObjectPlayable::stateTransitionJumping (stand still)", on_jump_state) &&
           cpu::hook_entry(jump_update, "GameObjectPlayable::updateJumping (stand still)", on_jump_update);
}

}  // namespace zero_g_jump
