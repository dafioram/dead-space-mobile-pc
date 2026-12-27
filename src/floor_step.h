// Lets the player walk over low steps and onto slopes at any frame rate.
//
// The game moves the player's body, an upright capsule that touches the floor, by its speed, and after every update puts it
// back on the floor that a ray finds under its middle (GameObject::snapToFloor). At a step, or where a slope begins, the
// round lower end of the body gets there before its middle does. Physics pushes it up, and the ray, still on the lower
// floor, pulls it down again. The further the body moves in one update, the sooner its middle is past the edge: at 30
// updates a second this is a hitch, at 144 the player can stay there for good. All editions of the game do this.
//
// After the ray, this module also lowers a sphere as wide as the body, which finds the step the body is on, and raises the
// body by as much. That depends only on where the body is. Which floor counts, its normal (which turns the player in
// Zero-G) and falling remain up to the ray. The game has such a sphere itself, unused (Tweaks +0x74), but it also replaces
// the normal: in Zero-G the player then rolls over the edge of a door sill onto its side.
#pragma once

namespace floor_step {
// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();
}  // namespace floor_step
