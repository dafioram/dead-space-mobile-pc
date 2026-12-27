#include "pickup_label.h"

#include <bit>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace {
constexpr u32 kLimit = 0x12f488, kSize = 0x1ceb44;
constexpr std::pair<u32, u32> kWords[] = {{kLimit, 0xeb0400ca}, {kLimit + 4, 0xe2800d36}, {kLimit + 8, 0xedd07a00}, {kSize, 0x03a01c01}, {kSize + 4, 0x13a01080}};
bool g_symbols = false;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
u32 word(u32 at) { return mem::r32(mem::ELF_BASE + at); }
void restore() {
    for (auto [at, w] : kWords) mem::w32(mem::ELF_BASE + at, w);
}
bool unchanged() {
    for (auto [at, w] : kWords)
        if (word(at) != w) return false;
    return true;
}
// What MOVW r0 / MOVT r0 at the limit load, and the immediate of the MOVEQ
float loaded_limit() {
    const auto imm = [](u32 w) { return (w >> 4 & 0xf000) | (w & 0xfff); };
    require((word(kLimit) & 0xfff0f000) == 0xe3000000 && (word(kLimit + 4) & 0xfff0f000) == 0xe3400000, "MOVW r0, MOVT r0");
    return std::bit_cast<float>(imm(word(kLimit)) | imm(word(kLimit + 4)) << 16);
}
int loaded_size() { return int(std::rotr(word(kSize) & 0xff, int(word(kSize) >> 8 & 0xf) * 2)); }

void test() {
    require(!pickup_label::install(2160), "a missing symbol does not touch guest memory");
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x1d0000);
    restore();
    require(!pickup_label::install(2160) && unchanged(), "a missing symbol changes nothing");
    g_symbols = true;
    for (auto [at, w] : kWords) {
        mem::w32(mem::ELF_BASE + at, w ^ 1);
        require(!pickup_label::install(2160) && word(at) == (w ^ 1), "unfamiliar code changes nothing");
        mem::w32(mem::ELF_BASE + at, w);
        require(unchanged(), "nor the rest");
    }
    for (auto [height, limit, size] : {std::tuple{480, 200.0f, 256}, {720, 200.0f, 256}, {900, 250.0f, 256}, {1080, 300.0f, 256}, {1440, 400.0f, 512}, {2160, 600.0f, 512}, {4320, 1200.0f, 1024}, {9000, 2500.0f, 1024}}) {
        restore();
        require(pickup_label::install(height), "installed");
        require(loaded_limit() == limit, "the limit is the same part of every screen, and never below the game's");
        require(loaded_size() == size && (word(kSize) & 0xfffff000) == 0x03a01000, "the picture is large enough");
        require(word(kLimit + 8) == 0xee070a90 && word(kSize + 4) == 0x13a01080, "VMOV s15,r0; the other size is left alone");
    }
}
void test_panels() {
    constexpr u32 kFull = 0xb2fc8;
    g_symbols = false;
    mem::w32(mem::ELF_BASE + kFull, 0xe3500003), mem::w32(mem::ELF_BASE + kFull + 4, 0xda000029);
    require(!pickup_label::install_panels() && word(kFull) == 0xe3500003, "a missing symbol changes nothing");
    g_symbols = true;
    mem::w32(mem::ELF_BASE + kFull + 4, 0);
    require(!pickup_label::install_panels() && word(kFull) == 0xe3500003, "nor does unfamiliar code");
    mem::w32(mem::ELF_BASE + kFull + 4, 0xda000029);
    require(pickup_label::install_panels() && word(kFull) == (0xe3500000 | (pickup_label::kPanels - 1)), "CMP r0, #7");
    require(!pickup_label::install_panels() && word(kFull) == (0xe3500000 | (pickup_label::kPanels - 1)), "only once");
}
}  // namespace

namespace elf {
u32 find(const std::string& name) {
    if (!g_symbols) return 0;
    if (name == "_ZN14LayerGameWorld13getPickupQuadEv") return mem::ELF_BASE + 0xb2f3c;
    return mem::ELF_BASE + (name.find("PickupQuad") != std::string::npos ? 0x1ceb14 : 0x12ee14);
}
}  // namespace elf
namespace logging {
void write(char, const char*, ...) {}
}  // namespace logging

int main() {
    try {
        test();
        test_panels();
        std::cout << "Item label size tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
