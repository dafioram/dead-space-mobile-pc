// Keeps a body from pushing the Ripper's held blade through the floor or a wall.
//
// The blade flies to the point that is aimed at and is stopped by the level, by fixtures and by the parts of a body. In every
// update the game moves it out of the one thing it touches first (WeaponRipper::updateBlade). Under a body that lies on the
// floor this is always the body, which pushes the blade down a little each time until it is below the floor. There the floor
// holds it back from the other side, and it stays until its time is over. This is so in the original game.
//
// An update that presses the blade into the level is therefore done again with only the level in its way: the blade goes on
// through the body, towards the point that is aimed at.
#pragma once

namespace ripper_blade {
// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();
}  // namespace ripper_blade
