#include "room_fog.h"

#include <unordered_map>

#include "cpu.h"
#include "elf_loader.h"
#include "memory.h"

namespace room_fog {
namespace {

constexpr u32 kPlayer = 0xd4, kRooms = 0x170 + 0x14;                                      // GameWorld
constexpr u32 kUsualFrom = 0x2c0, kUsualTo = 0x2c4, kFog = 0x330;                          // GameWorld
constexpr u32 kFogFrom = 0x44, kFogTo = 0x48;                                              // m3g::Fog
constexpr u32 kNodeLow = 0x28, kNodeHigh = 0x38, kNodeDrawn = 0x4c, kNodeVisible = 0x50;   // CullNode
constexpr u32 kShown = 0x12c;                                                              // m3g::Node
constexpr u32 kObjectInfo = 0x2c, kInfoBox = 0x148, kBody = 0x58, kBodyPosition = 0x34;    // GameObjectLocator, GameObject
constexpr u32 kSetByLocator = 0x137798;                                                    // GameObjectLocator::onPlayerEnter
constexpr float kLate = 2.0f;
constexpr u32 kShafts = 0x248, kShaftStride = 0xc;                                         // GameWorld
constexpr u32 kShaftNode = 0, kShaftIsFog = 8, kShaftIsPoint = 9, kShaftAxis = 0x14, kShaftMiddle = 0x3c;
constexpr u32 kNearDistances[] = {0x354, 0x358, 0x36c, 0x370};                             // Tweaks, in square metres
constexpr float kPlaneReach = 50.0f;                                                       // the original's

Frame g_frame;
bool g_have_zone = false;
u32 g_zone_world = 0;
Box g_zone{};
std::unordered_map<u32, float> g_shafts;
u32 g_tweaks = 0;

float number(u32 at) {
    const u32 bits = mem::r32(at);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
bool read_box(u32 low, u32 high, Box& out) {
    if (!mem::range_mapped(low, 12) || !mem::range_mapped(high, 12)) return false;
    for (u32 i = 0; i < 3; i++) {
        const float a = number(low + 4 * i), b = number(high + 4 * i);
        if (!std::isfinite(a) || !std::isfinite(b)) return false;
        out.lo[i] = std::min(a, b), out.hi[i] = std::max(a, b);  // (some zones have them the wrong way round)
    }
    return true;
}

// GameWorld::setFogOverride(from, to, at once): by a zone the player enters (r4: the zone), or by a scene
void on_fog_moved(cpu::Ctx& c) {
    g_have_zone = false;
    if (c.lr() != mem::ELF_BASE + kSetByLocator) return;
    const u32 zone = c.reg(4), info = mem::range_mapped(zone, kObjectInfo + 4) ? mem::r32(zone + kObjectInfo) : 0;
    const u32 box = mem::range_mapped(info, kInfoBox + 4) ? mem::r32(info + kInfoBox) : 0;
    g_have_zone = read_box(box, box + 0x10, g_zone);
    g_zone_world = c.reg(0);
}

// What the original measures from the player, from the camera: to the middle of a light shaft; to the plane of a fog bank
void collect_shafts(u32 world, const float* eye) {
    g_shafts.clear();
    if (!mem::range_mapped(world, kShafts + 8) || !eye) return;
    const u32 first = mem::r32(world + kShafts), last = mem::r32(world + kShafts + 4);
    if (last < first || last - first > 0x10000 || !mem::range_mapped(first, last - first)) return;
    for (u32 at = first; at + kShaftStride <= last; at += kShaftStride) {
        const u32 shaft = mem::r32(at);
        if (!mem::range_mapped(shaft, kShaftMiddle + 12)) continue;
        float away[3], across = 0, distance = 0;
        for (u32 i = 0; i < 3; i++) {
            away[i] = eye[i] - number(shaft + kShaftMiddle + 4 * i);
            distance += away[i] * away[i];
            across += away[i] * number(shaft + kShaftAxis + 0x10 * i);
        }
        distance = std::sqrt(distance);
        if (!mem::r8(shaft + kShaftIsPoint) && distance < kPlaneReach) distance = std::min(distance, std::fabs(across));
        g_shafts[mem::r32(shaft + kShaftNode)] = opacity_near(distance, mem::r8(shaft + kShaftIsFog) != 0);
    }
}

bool shown(u32 node) {
    const u32 drawn = mem::r32(node + kNodeDrawn);
    return drawn ? mem::range_mapped(drawn, kShown + 1) && mem::r8(drawn + kShown) : mem::r8(node + kNodeVisible);
}

}  // namespace

const Frame& frame() { return g_frame; }

Range usual_for(Range fog) { return fog.to - fog.from < kLate + 0.1f ? g_frame.late : g_frame.usual; }

float shaft_opacity(u32 node) {
    const auto it = g_shafts.find(node);
    return it == g_shafts.end() ? 1.0f : it->second;
}

void collect(u32 world, const float* eye) {
    g_frame.active = false;
    if (const u32 tweaks = g_tweaks ? cpu::call(g_tweaks) : 0; mem::range_mapped(tweaks, kNearDistances[3] + 4))
        for (const u32 at : kNearDistances) mem::w32(tweaks + at, 0x358637bdu);  // 0.000001: the original's own fading near the player
    collect_shafts(world, eye);
    if (!mem::range_mapped(world, kFog + 4)) return;
    const u32 fog = mem::r32(world + kFog), player = mem::r32(world + kPlayer);
    if (!mem::range_mapped(fog, kFogTo + 4) || !mem::range_mapped(player, kBody + 4)) return;
    const Range usual{number(world + kUsualFrom), number(world + kUsualTo)};
    if (!(usual.to > 0.0f) || !(number(fog + kFogTo) > usual.to + 0.1f)) return;
    const u32 body = mem::r32(player + kBody);
    if (!mem::range_mapped(body, kBodyPosition + 12) || !eye) return;
    const float at[3] = {number(body + kBodyPosition), number(body + kBodyPosition + 4), number(body + kBodyPosition + 8)};
    const Box* zone = g_have_zone && g_zone_world == world ? &g_zone : nullptr;
    g_frame.open.clear(), g_frame.beyond.clear();
    if (zone) g_frame.open.push_back(*zone);
    const u32 first = mem::r32(world + kRooms), last = mem::r32(world + kRooms + 4);
    if (last < first || last - first > 4096 || !mem::range_mapped(first, last - first)) return;
    for (u32 at_room = first; at_room < last; at_room += 4) {
        const u32 room = mem::r32(at_room), node = mem::range_mapped(room, 4) ? mem::r32(room) : 0;
        Box box;
        if (!mem::range_mapped(node, kNodeVisible + 1) || !shown(node) || !read_box(node + kNodeLow, node + kNodeHigh, box)) continue;
        auto& list = is_open(box, zone, at, eye) ? g_frame.open : g_frame.beyond;
        if (list.size() < (&list == &g_frame.open ? kMostOpen : kMostBeyond)) list.push_back(box);
    }
    if (g_frame.beyond.empty()) return;
    g_frame.usual = usual;
    g_frame.late = {std::max(usual.from, usual.to - kLate), usual.to};
    g_frame.edge = zone ? kZoneEdge : kSceneEdge;
    g_frame.active = true;
    g_frame.number++;
}

bool install() {
    const u32 moved = elf::find("_ZN9GameWorld14setFogOverrideEffa");
    if (!moved || mem::r32(mem::ELF_BASE + kSetByLocator - 4) != 0xeb039465) return false;  // BL to it, in onPlayerEnter
    g_tweaks = elf::find("_ZN6Tweaks3getEv");
    return cpu::hook_entry(moved, "GameWorld::setFogOverride", on_fog_moved);
}

}  // namespace room_fog
