#include "oxygen_use.h"

#include <bit>

#include "cpu.h"
#include "elf_loader.h"

namespace oxygen {
namespace {
struct Symbols {
    u32 table, on_open, refill, full;
};
// Cached once every symbol was found (a lookup made before the guest library loaded is retried).
const Symbols& symbols() {
    static Symbols s{};
    if (!s.table || !s.on_open || !s.refill || !s.full)
        s = {elf::find("_ZTV12GameObjectO2"), elf::find("_ZN12GameObjectO26onOpenEv"),
             elf::find("_ZN18GameObjectPlayable15triggerO2RefillEv"), elf::find("_ZNK18GameObjectPlayable8getO2MaxEv")};
    return s;
}

constexpr u32 kState = 0x34c, kAir = 0x354;  // GameObjectPlayable

// The code is re-read on every call (never cached), so a different core is not trusted.
bool supported(const Symbols& s) {
    if (!s.table || !s.full || s.on_open != mem::ELF_BASE + 0x12d0ec || s.refill != mem::ELF_BASE + 0x18b5d8) return false;
    const struct {
        u32 at, word;
    } words[] = {
        {s.on_open + 0x0c, 0xea017936},  // b     GameObjectPlayable::triggerO2Refill
        {s.refill + 0x04, 0xe590334c},   // ldr   r3, [r0, #0x34c]
        {s.refill + 0x10, 0xe3530002},   // cmp   r3, #2
        {s.refill + 0x14, 0x13a00000},   // movne r0, #0   and return
    };
    for (const auto& w : words)
        if (!mem::range_mapped(w.at, 4) || mem::r32(w.at) != w.word) return false;
    return true;
}
}  // namespace

interact::Outcome station_outcome(u32 station, u32 player) {
    const Symbols& sym = symbols();
    if (!supported(sym) || !mem::range_mapped(station, 4) || mem::r32(station) != sym.table + 8 || !mem::range_mapped(player, kAir + 4))
        return interact::Outcome::unverified;
    const u32 state = mem::r32(player + kState);
    if (state != kLosingAir) return interact::Outcome::declines;
    return decide(state, std::bit_cast<float>(mem::r32(player + kAir)), std::bit_cast<float>(cpu::call(sym.full, {player})));
}
}  // namespace oxygen
