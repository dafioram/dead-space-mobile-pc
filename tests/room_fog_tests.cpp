#include "room_fog.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

#include "cpu.h"
#include "elf_loader.h"
#include "memory.h"

namespace {
using room_fog::Box;
constexpr u32 kWorld = mem::ELF_BASE + 0x200000, kPlayer = kWorld + 0x1000, kFog = kWorld + 0x1800, kRooms = kWorld + 0x2000, kZone = kWorld + 0x3000,
              kShafts = kWorld + 0x4000, kTweaks = kWorld + 0x5000;
std::map<std::string, u32> g_symbols;
cpu::HleFn g_moved = nullptr;
u32 g_regs[16] = {};
float g_eye[3] = {0, 1, 0};
bool g_camera = true;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
void put(u32 at, float v) {
    u32 bits;
    std::memcpy(&bits, &v, 4);
    mem::w32(at, bits);
}
void put(u32 at, const float (&v)[3]) {
    for (u32 i = 0; i < 3; i++) put(at + 4 * i, v[i]);
}

void test_rules() {
    const float player[3] = {0, 1, 0}, eye[3] = {0, 2, -3}, in_corridor[3] = {25, 1, 0};
    const Box hall{{-20, 0, -20}, {20, 10, 20}}, zone{{-18, -1, -18}, {18, 12, 18}}, corridor{{20, 0, -2}, {40, 3, 2}};
    require(room_fog::share_inside(corridor, zone) == 0 && std::fabs(room_fog::share_inside(hall, zone) - 0.81f) < 1e-3f, "share of a room");
    require(room_fog::is_open(hall, &zone, player, eye), "a room that is mostly inside the zone is open");
    require(!room_fog::is_open(corridor, &zone, player, eye), "the corridor beside it is not");
    require(room_fog::is_open({{-100, -50, -100}, {100, 50, 100}}, &zone, player, eye), "a place under the sky is open");
    require(!room_fog::is_open({{-60, 0, -20}, {180, 30, 40}}, &zone, player, eye), "a long tunnel is open as far as the zone goes, not all of it");
    require(room_fog::is_open(hall, nullptr, player, eye) && !room_fog::is_open(corridor, nullptr, player, eye), "in a scene the room of the player is open");
    require(room_fog::is_open(corridor, nullptr, player, in_corridor), "and that of the camera");
    float last = 0;
    for (float d = 0; d < 9; d += 0.1f) {
        for (bool fog : {false, true}) require(room_fog::opacity_near(d, fog) >= 0 && room_fog::opacity_near(d, fog) <= 1, "opacity in range");
        require(room_fog::opacity_near(d, false) >= last, "a shaft only gets clearer with the distance to the camera");
        last = room_fog::opacity_near(d, false);
    }
    require(room_fog::opacity_near(1, false) == 0 && room_fog::opacity_near(3.1f, false) == 1, "gone at the camera, whole a few steps away");
    require(room_fog::opacity_near(0.5f, true) == 0 && room_fog::opacity_near(2.5f, true) == 1, "the same for a fog bank");
}

void add_room(u32 i, const Box& box, bool shown) {
    const u32 room = kRooms + 0x100 + i * 0x80, node = room + 0x10;
    mem::w32(kRooms + 4 * i, room);
    mem::w32(room, node);
    put(node + 0x28, box.lo), put(node + 0x38, box.hi);
    mem::w32(node + 0x4c, 0), mem::w8(node + 0x50, shown);
    mem::w32(kWorld + 0x184, kRooms), mem::w32(kWorld + 0x188, kRooms + 4 * (i + 1));
}
void collect() { room_fog::collect(kWorld, g_camera ? g_eye : nullptr); }
void fog_to(float from, float to) { put(kFog + 0x44, from), put(kFog + 0x48, to); }

void test_game() {
    require(!room_fog::install(), "a missing symbol does not touch guest memory");
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x210000);
    g_symbols = {{"_ZN9GameWorld14setFogOverrideEffa", mem::ELF_BASE + 0x21c930 - 0x100000}, {"_ZN6Tweaks3getEv", 1}};
    require(!room_fog::install() && !g_moved, "other code is left alone");
    mem::w32(mem::ELF_BASE + 0x137794, 0xeb039465);
    require(room_fog::install() && g_moved, "installed");

    mem::w32(kWorld + 0xd4, kPlayer), mem::w32(kPlayer + 0x58, kPlayer + 0x100);
    put(kPlayer + 0x134, {0, 1, 0});
    put(kWorld + 0x2c0, 10.0f), put(kWorld + 0x2c4, 25.0f), mem::w32(kWorld + 0x330, kFog);
    add_room(0, {{-20, 0, -20}, {20, 10, 20}}, true);
    add_room(1, {{20, 0, -2}, {40, 3, 2}}, true);
    add_room(2, {{40, 0, -2}, {60, 3, 2}}, false);
    fog_to(10, 25);
    collect();
    require(!room_fog::frame().active, "nothing to do with the usual fog");

    // the player enters the zone; its box is stored the wrong way round
    mem::w32(kZone + 0x2c, kZone + 0x100), mem::w32(kZone + 0x248, kZone + 0x300);
    put(kZone + 0x300, {18, 12, 18}), put(kZone + 0x310, {-18, -1, -18});
    g_regs[0] = kWorld, g_regs[4] = kZone, g_regs[14] = mem::ELF_BASE + 0x137798;
    cpu::Ctx c{};
    g_moved(c);
    fog_to(10, 300);
    collect();
    const auto& frame = room_fog::frame();
    require(frame.active && frame.open.size() == 2 && frame.beyond.size() == 1, "the zone and its room are open, the corridor is beyond, a hidden room does not count");
    require(frame.open[0].lo[0] == -18 && frame.open[0].hi[2] == 18, "the zone's box is put right");
    require(frame.beyond[0].lo[0] == 20 && frame.edge == room_fog::kZoneEdge, "the corridor");
    require(room_fog::usual_for({10, 300}).from == 10 && room_fog::usual_for({10, 300}).to == 25, "the usual fog");
    require(room_fog::usual_for({298, 300}).from == 23 && room_fog::usual_for({298, 300}).to == 25, "the usual fog of the lamps");
    const unsigned number = frame.number;
    collect();
    require(frame.number != number, "every frame has its own number");

    // a scene moves the fog: no zone
    g_regs[14] = 0;
    g_moved(c);
    collect();
    require(frame.active && frame.open.size() == 1 && frame.beyond.size() == 1 && frame.edge == room_fog::kSceneEdge, "in a scene: the player's room");
    g_camera = false;
    collect();
    require(!frame.active, "without a camera the original fog stays");
    g_camera = true;
    put(kFog + 0x48, std::numeric_limits<float>::quiet_NaN());
    collect();
    require(!frame.active, "nothing is made of a value that is no distance");

    // light shafts: 4 m and 1 m from the camera; a fog bank 1 m in front of it, with its middle far to the side
    for (u32 i = 0; i < 3; i++) {
        const u32 shaft = kShafts + 0x100 + i * 0x80;
        mem::w32(kShafts + 0xc * i, shaft), mem::w32(shaft, 0x1000 + i);
        mem::w8(shaft + 8, i == 2), mem::w8(shaft + 9, i != 2);
        put(shaft + 0x34, 1.0f);  // its plane faces z
    }
    put(kShafts + 0x13c, {4, 1, 0}), put(kShafts + 0x1bc, {1, 1, 0}), put(kShafts + 0x23c, {30, 1, 0.5f});
    mem::w32(kWorld + 0x248, kShafts), mem::w32(kWorld + 0x24c, kShafts + 3 * 0xc);
    collect();
    require(room_fog::shaft_opacity(0x1000) == 1 && room_fog::shaft_opacity(0x1001) == 0, "a shaft is gone only at the camera");
    require(room_fog::shaft_opacity(0x1002) == 0, "a fog bank is measured to its plane");
    require(room_fog::shaft_opacity(0x9999) == 1, "anything else is left alone");
    require(mem::r32(kTweaks + 0x354) != 0 && mem::r32(kTweaks + 0x354) == mem::r32(kTweaks + 0x370), "the original's own fading near the player is off");
}
}  // namespace

namespace elf {
u32 find(const std::string& name) { return g_symbols.count(name) ? g_symbols[name] : 0; }
}  // namespace elf
namespace cpu {
u32 Ctx::reg(int i) const { return g_regs[i]; }
u32 call(u32, std::initializer_list<u32>) { return kTweaks; }
bool hook_entry(u32, const std::string&, HleFn fn) { return g_moved = fn, true; }
}  // namespace cpu
int main() {
    try {
        test_rules();
        test_game();
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::cout << "Room fog checks passed.\n";
}
