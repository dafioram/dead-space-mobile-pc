// Retail bug: a headless Slasher's swing uses the Uber Slasher's damage for a normal one and the other way round.
#pragma once

namespace headless_damage {
// Called after library loading and before any guest execution. Any other library is left unchanged.
bool install();
}  // namespace headless_damage
