#include "headless_damage.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace {
constexpr u32 kBranch = mem::ELF_BASE + 0x15c188, kOriginal = 0x0a000096, kFixed = 0x1a000096;
constexpr std::pair<u32, u32> kWords[] = {{0x15c180, 0xe593f038}, {0x15c184, 0xe31000ff}, {0x15c188, 0x0a000096}, {0x15c18c, 0xeb034d89}, {0x15c190, 0xe59064c0}, {0x15c194, 0xe28d500c}, {0x15c3e8, 0xeb034cf2}, {0x15c3ec, 0xe59064b8}, {0x15c3f0, 0xeaffff67}};
u32 g_symbol = 0;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
// Target of an ARM branch at `at`
u32 target(u32 at) { return at + 8 + u32(s32(mem::r32(at) << 8) >> 6); }

void test() {
    require(!headless_damage::install(), "a missing symbol does not touch guest memory");
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x160000);
    for (auto [at, word] : kWords) mem::w32(mem::ELF_BASE + at, word);
    require(!headless_damage::install() && mem::r32(kBranch) == kOriginal, "a missing symbol changes nothing");
    g_symbol = mem::ELF_BASE + 0x15c16c;
    require(!headless_damage::install() && mem::r32(kBranch) == kOriginal, "a moved function changes nothing");
    g_symbol = mem::ELF_BASE + 0x15c168;
    for (auto [at, word] : kWords) {
        mem::w32(mem::ELF_BASE + at, word ^ 1);
        const u32 before = mem::r32(kBranch);
        require(!headless_damage::install() && mem::r32(kBranch) == before, "unfamiliar code changes nothing");
        mem::w32(mem::ELF_BASE + at, word);
    }
    require(headless_damage::install() && mem::r32(kBranch) == kFixed, "the branch is turned round");
    require(target(kBranch) == mem::ELF_BASE + 0x15c3e8, "it still goes to the same place");
    for (auto [at, word] : kWords)
        require(mem::ELF_BASE + at == kBranch || mem::r32(mem::ELF_BASE + at) == word, "nothing else is changed");
    require(!headless_damage::install() && mem::r32(kBranch) == kFixed, "a second call does not turn it back");
}
}  // namespace

namespace elf {
u32 find(const std::string&) { return g_symbol; }
}  // namespace elf
namespace logging {
void write(char, const char*, ...) {}
}  // namespace logging

int main() {
    try {
        test();
        std::cout << "Headless Slasher damage patch tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
