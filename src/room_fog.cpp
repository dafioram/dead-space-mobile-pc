#include "room_fog.h"

#include <unordered_map>

#include "cpu.h"
#include "elf_loader.h"
#include "game_layout.h"
#include "memory.h"

namespace room_fog {
namespace {

constexpr u32 kPlayer = 0xd4, kRooms = 0x170 + 0x14;                                      // GameWorld
constexpr u32 kUsualFrom = 0x2c0, kUsualTo = 0x2c4, kFog = 0x330;                          // GameWorld
constexpr u32 kFogFrom = 0x44, kFogTo = 0x48;                                              // m3g::Fog
constexpr u32 kNodeLow = 0x28, kNodeHigh = 0x38, kNodeDrawn = 0x4c, kNodeVisible = 0x50;   // CullNode
constexpr u32 kShown = 0x12c;                                                              // m3g::Node
constexpr u32 kObjectInfo = 0x2c, kInfoBox = 0x148, kBody = 0x58, kBodyPosition = 0x34;    // GameObjectLocator, GameObject
constexpr u32 kObjectWorld = 0x10, kObjectType = 0x28, kFogZone = 0x2a;                    // GameObject
constexpr u32 kZoneWatches = 0x174, kZoneEntered = 0x175;                                  // GameObjectLocator
constexpr u32 kSetByLocator = 0x137798;                                                    // GameObjectLocator::onPlayerEnter
constexpr float kLate = 2.0f;
constexpr u32 kShafts = 0x248, kShaftStride = 0xc;                                         // GameWorld
constexpr u32 kShaftNode = 0, kShaftIsFog = 8, kShaftIsPoint = 9, kShaftAxis = 0x14, kShaftMiddle = 0x3c;
constexpr u32 kNearDistances[] = {0x354, 0x358, 0x36c, 0x370};                             // Tweaks, in square metres
constexpr float kPlaneReach = 50.0f;                                                       // the original's

Frame g_frame;
struct Zone {
    u32 object = 0;
    Box box{};
    bool seen = false, inside = false;  // the player, in the frame before
    std::vector<Box> ways;              // in and out, where the player has gone through
};
std::vector<Zone> g_zones;  // the open rooms of the level
u32 g_zone_world = 0;
int g_look_again = 0;      // frames until the level is searched for them again
bool g_scene = false;      // the fog was last moved by a scene, not by a zone
bool g_have_last = false;  // where the player was in the frame before
float g_last[3];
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

bool player_at(u32 world, float out[3]) {
    const u32 player = mem::r32(world + kPlayer), body = mem::range_mapped(player, kBody + 4) ? mem::r32(player + kBody) : 0;
    if (!mem::range_mapped(body, kBodyPosition + 12)) return false;
    for (u32 i = 0; i < 3; i++) out[i] = number(body + kBodyPosition + 4 * i);
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

constexpr float kStep = 2.0f;  // metres in one frame: more is no walking (a new level, a respawn)
constexpr std::size_t kMostWays = 16;
void find_zones(u32 world) {
    if (world == g_zone_world && --g_look_again > 0) return;
    std::vector<Zone> before;
    if (world == g_zone_world) before.swap(g_zones);
    g_zones.clear(), g_zone_world = world, g_look_again = 30;
    const u32 first = mem::r32(world + layout::world::kObjectsBegin), last = mem::r32(world + layout::world::kObjectsEnd);
    if (last < first || last - first > 1200000 || !mem::range_mapped(first, last - first)) return;
    for (u32 at = first; at + layout::world::kObjectStride <= last; at += layout::world::kObjectStride) {
        const u32 object = mem::r32(at);
        if (!mem::range_mapped(object, kZoneEntered + 1) || mem::r32(object + kObjectType) != kFogZone) continue;
        const u32 info = mem::r32(object + kObjectInfo), box = mem::range_mapped(info, kInfoBox + 4) ? mem::r32(info + kInfoBox) : 0;
        Zone zone;
        zone.object = object;
        if (!read_box(box, box + 0x10, zone.box)) continue;
        for (Zone& known : before)
            if (known.object == object && std::memcmp(&known.box, &zone.box, sizeof zone.box) == 0) zone = std::move(known);
        g_zones.push_back(std::move(zone));
    }
}
// Where the player goes into the zones and out of them. Someone who starts inside, or is put there, has not come in.
void follow(u32 world) {
    find_zones(world);
    float at[3];
    if (!player_at(world, at)) {
        g_have_last = false;
        return;
    }
    float step = 0;
    for (int i = 0; i < 3; i++) step += (at[i] - g_last[i]) * (at[i] - g_last[i]);
    const bool walked = g_have_last && step < kStep * kStep;
    for (Zone& zone : g_zones) {
        const bool inside = zone.box.contains(at);
        if (walked && zone.seen && inside != zone.inside && zone.ways.size() < kMostWays) {
            const Box way = way_in(zone.box, inside ? g_last : at);
            if (std::none_of(zone.ways.begin(), zone.ways.end(), [&](const Box& w) { return std::memcmp(&w, &way, sizeof way) == 0; }))
                zone.ways.push_back(way);
        }
        zone.inside = inside, zone.seen = true;
    }
    std::copy(at, at + 3, g_last), g_have_last = true;
}
// For the player at this place. A zone that a script has switched off leaves the fog as it is.
float shut_of(const Zone& zone, const float at[3]) {
    if (!mem::r8(zone.object + kZoneWatches)) return 0;
    if (!zone.inside) return 1;
    float inside = INFINITY;
    for (const Box& way : zone.ways) inside = std::min(inside, way.distance(at));
    return shut_at(inside);
}
bool in_use(const Zone& zone, u32 world) {
    return mem::range_mapped(zone.object, kZoneEntered + 1) && mem::r32(zone.object + kObjectType) == kFogZone &&
           mem::r32(zone.object + kObjectWorld) == world && (mem::r8(zone.object + kZoneWatches) || mem::r8(zone.object + kZoneEntered));
}

// GameWorld::setFogOverride(from, to, at once): by a zone the player enters, or by a scene
void on_fog_moved(cpu::Ctx& c) { g_scene = c.lr() != mem::ELF_BASE + kSetByLocator; }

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
    follow(world);
    const u32 fog = mem::r32(world + kFog);
    if (!mem::range_mapped(fog, kFogTo + 4)) return;
    const Range usual{number(world + kUsualFrom), number(world + kUsualTo)};
    if (!(usual.to > 0.0f) || !(number(fog + kFogTo) > usual.to + 0.1f)) return;
    float at[3];
    if (!eye || !player_at(world, at)) return;
    // The open rooms the player is in, the clearest first; or the nearest one, while the game's fog comes back behind him
    struct Near {
        const Box* box;
        float shut, away;
    };
    std::vector<Near> zones;
    if (!g_scene)
        for (const Zone& zone : g_zones)
            if (in_use(zone, world)) zones.push_back({&zone.box, shut_of(zone, at), zone.box.distance(at)});
    std::stable_sort(zones.begin(), zones.end(), [](const Near& a, const Near& b) { return a.away != b.away ? a.away < b.away : a.shut < b.shut; });
    while (zones.size() > 1 && zones.back().away > 0) zones.pop_back();
    if (zones.size() > kMostZones) zones.resize(kMostZones);
    const Box* zone = zones.empty() ? nullptr : zones[0].box;
    g_frame.open.clear(), g_frame.beyond.clear(), g_frame.shut.clear();
    g_frame.rest = zone ? zones[0].shut : 0.0f;
    auto add_open = [&](const Box& box, float shut) {
        if (g_frame.open.size() < kMostOpen) g_frame.open.push_back(box), g_frame.shut.push_back(shut);
    };
    for (const Near& near_zone : zones) add_open(*near_zone.box, near_zone.shut);
    const u32 first = mem::r32(world + kRooms), last = mem::r32(world + kRooms + 4);
    if (last < first || last - first > 4096 || !mem::range_mapped(first, last - first)) return;
    for (u32 at_room = first; at_room < last; at_room += 4) {
        const u32 room = mem::r32(at_room), node = mem::range_mapped(room, 4) ? mem::r32(room) : 0;
        Box box;
        if (!mem::range_mapped(node, kNodeVisible + 1) || !shown(node) || !read_box(node + kNodeLow, node + kNodeHigh, box)) continue;
        if (is_open(box, zone, at, eye)) {
            add_open(box, g_frame.rest);
            continue;
        }
        if (g_frame.beyond.size() < kMostBeyond) g_frame.beyond.push_back(box);
        for (std::size_t i = 1; i < zones.size(); i++)  // of another open room
            if (is_open(box, zones[i].box, at, eye)) {
                add_open(box, zones[i].shut);
                break;
            }
    }
    if (g_frame.beyond.empty() && !(g_frame.rest > 0.0f)) return;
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
