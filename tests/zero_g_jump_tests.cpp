// The player stands still when a Zero-G jump begins (zero_g_jump.cpp), on synthetic guest memory.
#include "zero_g_jump.h"

#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace {
u32 g_regs[16] = {};
std::string g_missing;
cpu::HleFn g_hook = nullptr, g_update = nullptr;
constexpr u32 kFunction = mem::ELF_BASE + 0x194a50, kUpdate = mem::ELF_BASE + 0x196f34;
const std::string kStateName = "_ZN18GameObjectPlayable22stateTransitionJumpingENS_9JumpStateE", kUpdateName = "_ZN18GameObjectPlayable13updateJumpingEi";

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
}  // namespace

namespace logging {
bool g_verbose = false;
void write(char, const char*, ...) {}
}  // namespace logging

namespace elf {
u32 find(const std::string& name) {
    return name == g_missing ? 0 : name == kStateName ? kFunction : name == kUpdateName ? kUpdate : 0;
}
}  // namespace elf

namespace cpu {
u32 Ctx::reg(int i) const { return g_regs[i]; }
bool hook_entry(u32 address, const std::string&, HleFn fn) {
    require(address == kFunction || address == kUpdate, "the right functions");
    (address == kFunction ? g_hook : g_update) = fn;
    return true;
}
}  // namespace cpu

namespace {

const std::map<u32, u32> kCode = {
    {0x194a70, 0xe5841494}, {0x192ae4, 0xe3a01001}, {0x192ae8, 0xeb0007d8}, {0x188b2c, 0xedc47a6f}, {0x82c84, 0xe28cce13}};

void only_known_code() {
    require(!zero_g_jump::install() && !g_hook, "empty memory is not the game");
    for (const auto& [offset, word] : kCode) mem::w32(mem::ELF_BASE + offset, word);
    for (const auto& [offset, word] : kCode) {
        mem::w32(mem::ELF_BASE + offset, word ^ 1);
        require(!zero_g_jump::install() && !g_hook, "other code is left alone");
        mem::w32(mem::ELF_BASE + offset, word);
    }
    for (const std::string& name : {kStateName, kUpdateName}) {
        g_missing = name;
        require(!zero_g_jump::install() && !g_hook && !g_update, "nor without one of the functions");
    }
    g_missing.clear();
    require(zero_g_jump::install() && g_hook && g_update, "installed");
}

void a_walking_player_stops() {
    constexpr u32 kFull = 0x3f800000, kPlayerBytes = 0x600, kBodyBytes = 0x200;
    const u32 player = mem::data_alloc(kPlayerBytes), body = mem::data_alloc(kBodyBytes);
    cpu::Ctx c{nullptr};
    for (u32 state : {0u, 1u, 2u, 3u}) {
        for (u32 i = 0; i < kPlayerBytes; i += 4) mem::w32(player + i, kFull);
        for (u32 i = 0; i < kBodyBytes; i += 4) mem::w32(body + i, kFull);
        mem::w32(player + 0x58, body);
        g_regs[0] = player, g_regs[1] = state;
        g_hook(c);
        const bool stops = state == 1;  // take-off
        for (u32 i = 0; i < kPlayerBytes; i += 4)
            require(mem::r32(player + i) == (i == 0x58 ? body : stops && i >= 0x1bc && i < 0x1cc ? 0 : kFull),
                    stops ? "only where the player walks to is cleared" : "in flight and after it nothing is touched");
        for (u32 i = 0; i < kBodyBytes; i += 4)
            require(mem::r32(body + i) == (stops && i >= 0x130 && i < 0x140 ? 0 : kFull), "and the speed of the body");
    }
    mem::w32(player + 0x58, 0);
    g_regs[1] = 1;
    g_hook(c);  // no body
    g_regs[0] = 0;
    g_hook(c);  // no player
}

void a_wall_does_not_set_it_going() {
    constexpr u32 kFull = 0x3f800000;
    const u32 player = mem::data_alloc(0x600), body = mem::data_alloc(0x200);
    cpu::Ctx c{nullptr};
    for (u32 state : {0u, 1u, 2u, 3u}) {
        for (u32 i = 0; i < 0x200; i += 4) mem::w32(body + i, kFull);
        mem::w32(player + 0x58, body), mem::w32(player + 0x494, state), mem::w32(player + 0x1bc, kFull);
        g_regs[0] = player, g_regs[1] = 16;
        g_update(c);
        for (u32 i = 0; i < 0x200; i += 4)
            require(mem::r32(body + i) == (state == 1 && i >= 0x130 && i < 0x140 ? 0 : kFull), "only its speed, and only during the take-off");
        require(mem::r32(player + 0x1bc) == kFull && mem::r32(player + 0x494) == state, "nothing else of the player");
    }
    g_regs[0] = 0;
    g_update(c);  // no player
}

}  // namespace

int main() {
    try {
        require(mem::init(), "guest memory");
        mem::commit(mem::ELF_BASE, 0x200000);
        only_known_code();
        a_walking_player_stops();
        a_wall_does_not_set_it_going();
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
    std::cout << "zero-g jump tests passed\n";
}
