// When E goes to an oxygen station (oxygen_use.h), and that it wins over what lies in front of it (outcome.h).
#include "oxygen_use.h"

#include <bit>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"

namespace {
using interact::Outcome;
constexpr u32 kOpen = mem::ELF_BASE + 0x12d0ec, kRefill = mem::ELF_BASE + 0x18b5d8, kTable = mem::ELF_BASE + 0x1000, kFull = mem::ELF_BASE + 0x187a4c;
std::unordered_map<std::string, u32> g_symbols;
float g_full = 60;
u32 g_player = 0;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
void air(u32 state, float left) { mem::w32(g_player + 0x34c, state), mem::w32(g_player + 0x354, std::bit_cast<u32>(left)); }

void selection() {
    struct Candidate {
        bool selectable, in_hitbox;
        Outcome outcome;
    };
    using C = std::vector<Candidate>;
    C c{{true, true, Outcome::acts}, {true, true, Outcome::declines}, {true, true, Outcome::needed}};
    require(interact::best_selectable(c) == &c[2], "a station that is needed wins over usable drops closer to the aim");
    c[2].outcome = Outcome::acts;
    require(interact::best_selectable(c) == &c[0], "one that is not needed waits its turn");
    c[2] = {true, false, Outcome::needed};
    require(interact::best_selectable(c) == &c[0], "one out of reach does not take E");
    c[2] = {false, true, Outcome::needed};
    require(interact::best_selectable(c) == &c[0], "nor one that cannot be selected");
    C off{{true, true, Outcome::declines}, {true, true, Outcome::declines}, {true, true, Outcome::unverified}};
    require(interact::best_selectable(off) == &off[2], "a usable object wins over switched-off drops closer to the aim");
    off.pop_back();
    require(interact::best_selectable(off) == &off[0], "with nothing else there, the first of them still gets E");
    require(!interact::best_selectable(C{}), "nothing there, nothing picked");
}

void policy() {
    using oxygen::decide;
    for (u32 state : {0u, 1u, 3u, 4u, 5u}) require(decide(state, 1, 60) == Outcome::declines, "the game ignores E unless air is being lost");
    require(decide(2, 5, 60) == Outcome::needed && decide(2, 53.9f, 60) == Outcome::needed, "below 90% it is needed");
    require(decide(2, 54.1f, 60) == Outcome::acts && decide(2, 60, 60) == Outcome::acts, "above, other things may go first");
    require(decide(2, 60, 90) == Outcome::needed, "with a larger tank as well");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(decide(2, nan, 60) == Outcome::acts && decide(2, 5, nan) == Outcome::acts && decide(2, 0, 0) == Outcome::acts, "no guesses from values that make no sense");
}

void adapter() {
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x190000);
    const u32 station = mem::data_alloc(0x200, 8);
    g_player = mem::data_alloc(0x600, 8);
    mem::w32(station, kTable + 8);
    air(2, 5);
    require(oxygen::station_outcome(station, g_player) == Outcome::unverified, "no library, no opinion");
    g_symbols = {{"_ZTV12GameObjectO2", kTable}, {"_ZN12GameObjectO26onOpenEv", kOpen}, {"_ZN18GameObjectPlayable15triggerO2RefillEv", kRefill}, {"_ZNK18GameObjectPlayable8getO2MaxEv", kFull}};
    const std::pair<u32, u32> words[] = {{kOpen + 0x0c, 0xea017936}, {kRefill + 0x04, 0xe590334c}, {kRefill + 0x10, 0xe3530002}, {kRefill + 0x14, 0x13a00000}};
    for (auto [at, word] : words) mem::w32(at, word);
    require(oxygen::station_outcome(station, g_player) == Outcome::needed, "little air left");
    air(2, 59);
    require(oxygen::station_outcome(station, g_player) == Outcome::acts, "nearly full");
    air(4, 5);
    require(oxygen::station_outcome(station, g_player) == Outcome::declines, "being refilled");
    air(0, 60);
    require(oxygen::station_outcome(station, g_player) == Outcome::declines, "where there is air");
    air(2, 5);
    for (auto [at, word] : words) {
        mem::w32(at, word ^ 1);
        require(oxygen::station_outcome(station, g_player) == Outcome::unverified, "unfamiliar code is not trusted");
        mem::w32(at, word);
    }
    mem::w32(station, kTable + 12);
    require(oxygen::station_outcome(station, g_player) == Outcome::unverified, "nor another class");
}
}  // namespace

namespace elf {
u32 find(const std::string& name) {
    const auto it = g_symbols.find(name);
    return it == g_symbols.end() ? 0 : it->second;
}
}  // namespace elf
namespace cpu {
u32 call(u32 fn, std::initializer_list<u32> args) {
    require(fn == kFull && args.size() == 1 && *args.begin() == g_player, "asks for the size of the tank");
    return std::bit_cast<u32>(g_full);
}
}  // namespace cpu
namespace logging {
void write(char, const char*, ...) {}
}  // namespace logging

int main() {
    try {
        selection();
        policy();
        adapter();
        std::cout << "Oxygen station tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
