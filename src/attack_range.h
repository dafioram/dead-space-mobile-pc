// Retail bug: a Pregnant or an Exploder exactly 2 m from the player sends itself round in circles until the game
// runs out of stack and crashes.
#pragma once

namespace attack_range {
// Called after library loading and before any guest execution. Any other library is left unchanged.
bool install();
}  // namespace attack_range
