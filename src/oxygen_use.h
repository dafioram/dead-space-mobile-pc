#pragma once
#include "outcome.h"
#include "memory.h"

namespace oxygen {
// Read-only: would an oxygen station (GameObjectO2) do anything for the player now, and is it urgent? Game thread only.
// GameObjectO2::onOpen only calls GameObjectPlayable::triggerO2Refill, which returns at once unless the player is losing air.
//   needed:     losing air, and some of it is gone: E goes to the station even with drops lying in front of it.
//   acts:       losing air, but still nearly full: the station waits its turn like anything else. The air starts to fall
//               again right after a refill, and the station would keep E from the drops around it for good.
//   declines:   there is air here, or it is being refilled: E would have no effect.
//   unverified: not exactly this class, or the core's code is not the verified one.
interact::Outcome station_outcome(u32 station, u32 player);

constexpr float kNearlyFull = 0.9f;
constexpr u32 kLosingAir = 2;  // GameObjectPlayable::O2State
inline interact::Outcome decide(u32 state, float air, float full) {
    if (state != kLosingAir) return interact::Outcome::declines;
    return air < full * kNearlyFull ? interact::Outcome::needed : interact::Outcome::acts;
}
}  // namespace oxygen
