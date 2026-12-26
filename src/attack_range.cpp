#include "attack_range.h"

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace attack_range {
bool install() {
    // ai::ActionChasePlayer::start is done at once when the squared distance to the player is <= 4 (and the player is
    // in view). That resumes ai::ActionDecidePregnant / ActionDecideExploder, which attacks at < 4 and otherwise starts
    // a new chase, all within one call. At exactly 4 neither gives way: each calls the other until the stack is full.
    //   vcmpe.f32 s16, s15; vmrs; bpl <start a chase>
    // Turning that BPL (>=, or not a number) into a BHI (>, or not a number) makes 4 near enough to attack as well.
    constexpr u32 kBhi = 0x80000000, kCondition = 0xf0000000;
    const struct {
        const char* symbol;
        u32 function, compare, branch;  // offsets in the library; the branch's whole instruction
    } sites[] = {
        {"_ZN2ai20ActionDecidePregnant6resumeERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEENS_10Transition4TypeE",
         0x1576e8, 0x157828, 0x5affffce},
        {"_ZN2ai20ActionDecideExploder6resumeERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEENS_10Transition4TypeE",
         0x148264, 0x148360, 0x5a000021},
    };
    for (const auto& s : sites) {
        if (elf::find(s.symbol) != mem::ELF_BASE + s.function) {
            LOGW("attack range: unsupported library; fix not installed");
            return false;
        }
        const u32 expected[] = {0xedd07a00, 0xeeb48ae7, 0xeef1fa10, s.branch};  // VLDR s15,[r0]; VCMPE; VMRS; BPL
        for (u32 i = 0; i < 4; i++) {
            const u32 address = mem::ELF_BASE + s.compare + i * 4;
            if (!mem::range_mapped(address, 4) || mem::r32(address) != expected[i]) {
                LOGW("attack range: unsupported instruction at +%x; fix not installed", s.compare + i * 4);
                return false;
            }
        }
    }
    for (const auto& s : sites) mem::w32(mem::ELF_BASE + s.compare + 12, (s.branch & ~kCondition) | kBhi);
    LOGI("attack range: Pregnants and Exploders attack at exactly 2 m instead of looping");
    return true;
}
}  // namespace attack_range
