// The iPad game's display for Survival: the clock, the combo with the time it has left, and Credits and time as they are
// earned, at the top of the screen; "+hp" and added seconds at the enemy they were earned from.
//
// The Android game has the iPad's page for this (HUD_RIG_SURVIVAL) but no code that fills it. Its pieces are filled here and
// drawn over the game's own HUD_RIG, with the art of the iPad's ui_ingame.m3g.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "survival_mode_core.h"

namespace survival_hud {

struct Snapshot {
    bool active = false;
    bool timed = false;
    std::uint64_t clock_ms = 0;
    int combo = 0, combo_ms = 0;
};

// Called after library loading and before any guest execution. False if the game's code is not as expected.
// `snapshot` is called while the game draws.
bool install(std::function<Snapshot()> snapshot);

void reset();  // a new run, or none
void tick(int ms, int combo);

// What was earned, and the enemy (or 0) that it was earned from. These may be called from hooks.
void combo_hit(int combo, bool timed, bool heals, std::uint32_t object, survival_core::EnemyKind kind);
void kill(bool timed, std::uint32_t object, survival_core::EnemyKind kind, int brute_credits, bool quick);

// How far down the screen the display reaches, as a part of the screen's height.
float bottom();

}  // namespace survival_hud
