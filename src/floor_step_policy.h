// How far the player is raised over a step or the start of a slope. See floor_step.h.
#pragma once

#include <array>
#include <cmath>

namespace floor_step {

// The highest step that is walked over. In the game's levels there are some of 0.05, 0.17 and, at the airlocks of chapter 11,
// 0.3 m, and none between that and waist height. On the 45 degree slopes of the Zero-G rings the body touches 0.33 m up.
inline constexpr float kMaxStep = 0.35f;

// Radii tried for the probe, relative to the body's. It has to notice a step no later than the body does, and physics
// stops the body up to 2 cm before it touches. A probe that wide also reaches a wall that is walked along, which says
// nothing about the floor: then narrower ones are used.
inline constexpr std::array<float, 3> kProbeGrow = {0.02f, -0.01f, -0.05f};

// What a sphere found that was moved from the middle of the body straight down (against the body's up).
struct Found {
    bool hit = false;
    float travel = 0;     // how far it went
    float normal_up = 0;  // the surface's normal along up: 1 is level ground, 0 a wall
};

struct Raise {
    bool wall = false;  // the probe touched something beside the body: ask again with a narrower one
    float height = 0;
};

// `floor`: from the middle of the body down to the floor under it, where the game's own ray has put it.
inline Raise raise(const Found& found, float radius, float floor) {
    if (!found.hit || !std::isfinite(found.travel) || !std::isfinite(found.normal_up) || !std::isfinite(floor) || radius <= 0) return {};
    const float height = floor - radius - found.travel;  // above where the probe comes to rest on level ground
    if (height <= 0.001f) return {};
    // Where the probe touches it, not where it stops: it can also come to rest on the edge of something higher beside it.
    if (height + radius * (1.0f - found.normal_up) > kMaxStep) return {true, 0};
    return {false, height};
}

// In Zero-G the game turns the player to the floor that its ray finds under the middle of the body. Where two faces meet at
// an angle, that is only once the middle is past the corner, with the body already well up the next face. The right moment is
// earlier: when the middle is as far from the next face as from this one, so that the feet stay on the floor all the way.
//
// All values are of the face ahead, `up` being the body's.
struct Ahead {
    float normal_up = 0;    // its normal along up
    float normal_move = 0;  // its normal along the direction the player moves in; negative: it rises towards the player
    float distance = 0;     // from the middle of the body, straight to the face
    bool under = false;     // there is floor of this face where the feet would be
};
inline constexpr float kFlattest = 0.97f, kSteepest = 0.5f;  // 14 to 60 degrees: less is not noticed, more is a wall
inline constexpr float kTowards = -0.1f, kAway = 0.2f;

// `standing`: from the middle of the body to the floor. `turning`: it was already so in the last update; then standing still
// does not stop it, or the body would turn back.
inline bool turn_to(const Ahead& face, float standing, bool turning) {
    if (!face.under || !(face.normal_up > kSteepest && (turning || face.normal_up < kFlattest))) return false;
    if (!(face.distance <= standing + (turning ? 0.1f : 0.0f))) return false;
    return turning ? face.normal_move < kAway : face.normal_move < kTowards;
}

}  // namespace floor_step
