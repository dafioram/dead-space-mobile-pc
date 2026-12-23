#include "headless_damage.h"

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace headless_damage {
bool install() {
    // ai::ActionHeadlessRage is created with Tweaks +0x4c0 (7.5) as its damage, or +0x4b8 (15) for an Uber.
    // onDealDamageTriggerSuccessful, which lands the hit, asks isUber() again but has the two the other way round:
    //   +15c188  beq +15c3e8   not an Uber: +0x4b8 (15)
    //   +15c190  ldr r6, [r0, #0x4c0]   an Uber: 7.5
    // Turning that BEQ into a BNE gives each its own damage.
    constexpr u32 kBranch = 0x15c188, kFixed = 0x1a000096;  // BNE +15c3e8
    if (elf::find("_ZN2ai18ActionHeadlessRage29onDealDamageTriggerSuccessfulERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE") !=
        mem::ELF_BASE + 0x15c168) {
        LOGW("headless damage: unsupported library; fix not installed");
        return false;
    }
    const struct {
        u32 offset, expected;
    } guards[] = {
        {0x15c180, 0xe593f038}, {0x15c184, 0xe31000ff},                      // LDR pc,[r3,#0x38] (isUber); TST r0,#0xff
        {kBranch, 0x0a000096},  {0x15c18c, 0xeb034d89},                      // BEQ; BL Tweaks::get
        {0x15c190, 0xe59064c0}, {0x15c194, 0xe28d500c},                      // LDR r6,[r0,#0x4c0]; both paths meet here
        {0x15c3e8, 0xeb034cf2}, {0x15c3ec, 0xe59064b8}, {0x15c3f0, 0xeaffff67},  // BL Tweaks::get; LDR r6,[r0,#0x4b8]; B
    };
    for (const auto& g : guards) {
        const u32 address = mem::ELF_BASE + g.offset;
        if (!mem::range_mapped(address, 4) || mem::r32(address) != g.expected) {
            LOGW("headless damage: unsupported instruction at +%x; fix not installed", g.offset);
            return false;
        }
    }
    mem::w32(mem::ELF_BASE + kBranch, kFixed);
    LOGI("headless damage: normal and Uber Slashers' headless swings put the right way round");
    return true;
}
}  // namespace headless_damage
