// Gives each gun its own cooldown.
//
// The game has one timer for all guns (GameObjectPlayable +0x2f4). A shot sets it to the gun's fire speed, and changing guns
// does not touch it: after a shot with the Corer the Plasma Cutter cannot fire for up to 5 seconds either. Here every gun keeps
// its own time, which goes on while the gun is put away. The game goes on using its timer for the gun in hand.
#pragma once

namespace weapon_cooldowns {
// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();
}  // namespace weapon_cooldowns
