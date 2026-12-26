#include "attack_range.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace {
constexpr u32 kPregnant = mem::ELF_BASE + 0x157834, kExploder = mem::ELF_BASE + 0x14836c;
constexpr std::pair<u32, u32> kWords[] = {{0x157828, 0xedd07a00}, {0x15782c, 0xeeb48ae7}, {0x157830, 0xeef1fa10},
                                          {0x157834, 0x5affffce}, {0x148360, 0xedd07a00}, {0x148364, 0xeeb48ae7},
                                          {0x148368, 0xeef1fa10}, {0x14836c, 0x5a000021}};
u32 g_pregnant = 0, g_exploder = 0;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
// Target of an ARM branch at `at`
u32 target(u32 at) { return at + 8 + u32(s32(mem::r32(at) << 8) >> 6); }
bool untouched() { return mem::r32(kPregnant) == 0x5affffce && mem::r32(kExploder) == 0x5a000021; }

void test() {
    require(!attack_range::install(), "a missing symbol does not touch guest memory");
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x160000);
    for (auto [at, word] : kWords) mem::w32(mem::ELF_BASE + at, word);
    require(!attack_range::install() && untouched(), "a missing symbol changes nothing");
    g_pregnant = mem::ELF_BASE + 0x1576e8;
    g_exploder = mem::ELF_BASE + 0x148268;
    require(!attack_range::install() && untouched(), "a moved function changes nothing, in either place");
    g_exploder = mem::ELF_BASE + 0x148264;
    for (auto [at, word] : kWords) {
        mem::w32(mem::ELF_BASE + at, word ^ 1);
        const u32 pregnant = mem::r32(kPregnant), exploder = mem::r32(kExploder);
        require(!attack_range::install() && mem::r32(kPregnant) == pregnant && mem::r32(kExploder) == exploder,
                "unfamiliar code changes nothing, in either place");
        mem::w32(mem::ELF_BASE + at, word);
    }
    require(attack_range::install(), "the known library is patched");
    require(mem::r32(kPregnant) == 0x8affffce && mem::r32(kExploder) == 0x8a000021, "both branches become BHI");
    require(target(kPregnant) == mem::ELF_BASE + 0x157774 && target(kExploder) == mem::ELF_BASE + 0x1483f8,
            "they still start a chase");
    for (auto [at, word] : kWords)
        require(mem::ELF_BASE + at == kPregnant || mem::ELF_BASE + at == kExploder || mem::r32(mem::ELF_BASE + at) == word,
                "nothing else is changed");
    require(!attack_range::install() && mem::r32(kPregnant) == 0x8affffce, "a second call changes nothing");
}
}  // namespace

namespace elf {
u32 find(const std::string& name) { return name.find("Pregnant") != std::string::npos ? g_pregnant : g_exploder; }
}  // namespace elf
namespace logging {
void write(char, const char*, ...) {}
}  // namespace logging

int main() {
    try {
        test();
        std::cout << "Attack range patch tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
