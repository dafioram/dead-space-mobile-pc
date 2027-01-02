// The black fog in the distance is the same for all that is drawn. Normally all is black from 25 m on. In large open rooms, and in
// the opening scene, the game moves it away (to 200 or 300 m), and back as soon as the player leaves: a lamp at the end of the next
// corridor was lit from inside the room, went out one step later and came back when he was near.
//
// Now only the open room itself is seen from afar. The rooms beyond it keep the usual fog all the time, so what is ahead only ever
// gets clearer. On the way into an open room the original lit all of it in one step. Now it clears over the first metres inside, and
// closes the same way on the way back. From outside, and farther inside, all is as in the original. Native renderer only; Legacy
// draws the fog as the original does.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "memory.h"

namespace room_fog {

struct Box {
    float lo[3], hi[3];
    bool contains(const float p[3]) const {
        for (int i = 0; i < 3; i++)
            if (!(p[i] >= lo[i] && p[i] <= hi[i])) return false;
        return true;
    }
    float distance(const float p[3]) const {
        float sum = 0;
        for (int i = 0; i < 3; i++) {
            const float away = std::max({lo[i] - p[i], p[i] - hi[i], 0.0f});
            sum += away * away;
        }
        return std::sqrt(sum);
    }
    float side(int i) const { return std::max(0.0f, hi[i] - lo[i]); }
};
// How much of the box lies inside the other one, 0 to 1
inline float share_inside(const Box& box, const Box& other) {
    float share = 1;
    for (int i = 0; i < 3; i++) {
        const float common = std::min(box.hi[i], other.hi[i]) - std::max(box.lo[i], other.lo[i]);
        share *= std::clamp(common / std::max(box.side(i), 0.01f), 0.0f, 1.0f);
    }
    return share;
}

constexpr float kOutdoors = 100.0f;  // metres: the box of a place under the sky, which holds rooms too
constexpr float kTunnel = 2.5f;      // times longer than wide
// Is this room part of what can be seen from afar? `zone`: the part of the level the game has marked for it, or null in a scene,
// where it is the room of the player.
inline bool is_open(const Box& room, const Box* zone, const float player[3], const float eye[3]) {
    const float length = std::max(room.side(0), room.side(2)), width = std::min(room.side(0), room.side(2));
    if (width > kOutdoors) return true;
    // The game's part for the ride through the tubes ends inside one of them. Only that far (it is open by itself, see collect).
    if (zone && length > kOutdoors && length > kTunnel * width) return false;
    if (length > kOutdoors) return true;
    if (zone) return share_inside(room, *zone) >= 0.5f;
    return room.contains(player) || room.contains(eye);
}

// How much of an open room still has the usual fog, 0 to 1, for a player who is so far inside (0: at the way in)
constexpr float kWayIn = 4.0f;
inline float shut_at(float inside) {
    const float t = std::clamp(inside / kWayIn, 0.0f, 1.0f);
    return 1 - t * t * (3 - 2 * t);
}
// The way in: the part of the zone's edge around the place where the player went through it, from `outside`
constexpr float kHalfWay = 3.0f;
inline Box way_in(const Box& zone, const float outside[3]) {
    Box way;
    bool found = false;
    for (int i = 0; i < 3; i++) {
        const float at = std::clamp(outside[i], zone.lo[i], zone.hi[i]);
        const bool edge = !found && at != outside[i];
        way.lo[i] = edge ? at : std::max(zone.lo[i], at - kHalfWay), way.hi[i] = edge ? at : std::min(zone.hi[i], at + kHalfWay);
        found |= edge;
    }
    return way;
}

// Light shafts and glowing fog fade out before the camera is inside them, where they would cover the picture. The original does it
// 4 to 2 m (light) and 7 to 4 m (fog) from the player: they were seen from afar and gone when he came. Now only right at the camera.
inline float opacity_near(float distance, bool fog) {
    const float gone = fog ? 0.8f : 1.7f, full = fog ? 2.4f : 3.0f;  // (the middle of a shaft is above the camera)
    const float t = std::clamp((distance - gone) / (full - gone), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct Range {
    float from, to;  // clear up to here; black from here
};
struct Frame {
    bool active = false;       // the fog is farther away than usual now
    float edge = 0;            // over so many metres beyond the open room the one fog turns into the other
    unsigned number = 0;       // changes with every frame that has one
    Range usual{}, late{};     // the usual fog, and that of the lamps, which starts just before all is black
    std::vector<Box> open, beyond;
    std::vector<float> shut;   // for each open one: how much of it still has the usual fog
    float rest = 0;            // the same for what lies in none of the boxes
};
// The player leaves an open room at its edge: that near, neither fog hides anything. In a scene the camera is far away then.
constexpr float kZoneEdge = 6.0f, kSceneEdge = 0.5f;
constexpr std::size_t kMostOpen = 12, kMostBeyond = 24;  // sizes in the renderer's shader
constexpr std::size_t kMostZones = 4;

const Frame& frame();
// The usual fog for something that is drawn with this one
Range usual_for(Range fog);

// Game thread, right before the world is drawn: which rooms are drawn, and which of them are beyond the open one.
// `eye`: the camera, or null without the gameplay camera; everything is then drawn as in the original.
void collect(u32 world, const float* eye);
// The same thread: how much of a light shaft or fog bank (m3g::Node) is left for the camera, 0 to 1
float shaft_opacity(u32 node);
// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();

}  // namespace room_fog
