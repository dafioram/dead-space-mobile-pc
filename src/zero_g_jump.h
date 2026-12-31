// Keeps the player in place while a Zero-G jump begins.
//
// Before the player leaves the ground, the body turns towards the target for about half a second. For a grab, the game stops
// a walking player at once (GameObjectPlayable::stateTransition). It leaves that out for a jump, so whoever walked when
// the jump began went on sliding at that speed, nearly a metre, and flew from there instead of from the place from which
// the way was checked. Next to a wall the turning body was pushed away and slid too. The landing was not affected: its
// place is known before the jump.
#pragma once

namespace zero_g_jump {
// Called after library loading and before any guest execution. False, with nothing changed, if the code is not as expected.
bool install();
}  // namespace zero_g_jump
