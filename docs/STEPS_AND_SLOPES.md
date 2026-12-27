# Steps and slopes

Why the player used to be held up at low steps and at the start of slopes, mostly at high frame rates, and what the port
does about it (`src/floor_step.cpp`). Addresses are for the Android `libDeadSpace.so`.

## The cause

The player's body is an upright capsule, 2 m high and 0.45 m in radius, that touches the floor. In every update:

1. `GameObjectPlayable::updateAction` (`0x18f1f0`) gives it its speed, level with the floor it stands on.
2. Physics moves it and pushes it out of whatever it runs into.
3. `GameObject::snapToFloor` (`0x17ff84`) looks for the floor with a ray under its middle, and puts it exactly there.

At a step, or where a slope begins, the round lower end of the body arrives before its middle does. Physics pushes the body
up and back; the ray still finds the lower floor and pulls it down again. It gets past only if one update moves it far
enough. At 144 updates a second an update is 1.4 cm of walking, which is not enough. Running helps, because its steps are longer.

The iPad version has the same code with the same numbers, so this is how the game was made. At 30 or 60 frames a second it
is a hitch in most places, but in the Zero-G rings a walking player is held at 60 as well.

`snapToFloor` can also use a sphere instead of the ray (`Tweaks +0x74`, off, radius 0.4 m at `+0x78`). That gets over
steps, but it takes the direction of the floor from whatever the sphere touches. In Zero-G the player is turned to match,
and walking over a door sill ends with standing on the side of it.

## What the port does

The ray still decides which floor counts, its direction, and when the player falls. After it, a sphere slightly wider than
the body is lowered from the middle of the body. If it is stopped above the floor by a step or slope, the body is raised by
as much. This depends only on where the body is, so it is the same at any frame rate.

- Nothing that is touched more than 0.35 m above the floor counts. That is a wall.
- Only what the game itself regards as floor can raise the player: no enemies, bodies, crates or pickups.
- It applies while the game lets the player move. Jumps, grabs and cutscenes are left alone, and so are enemies.
- On ordinary ramps, which are all 17 degrees, the feet are 2 cm above the ground.

### Turning in Zero-G

In Zero-G the player stands on walls and ceilings: `GameObject::snapToFloorOrientation` (`0x17f08c`) turns the body to the
direction of the floor that `snapToFloor` left at `+0xf0`, 45 degrees in about a quarter of a second at any frame rate. As the ray
is under the middle of the body, that began only when the middle was past a corner, with the body already well up the next face.

The middle is as far from both faces before that: 0.41 m before a corner of 45 degrees. If the body turns there, the feet stay on
the floor all the way. So while the player walks towards a face, the port looks for it ahead, and gives its direction to the
game as soon as the middle is as near to it as to the floor.

- It has to rise by 14 to 60 degrees, and there has to be floor of it where the feet will be.
- Only walking towards it begins a turn. Both faces of a corner are near, and a player who stands there would swing to and fro.
- A turn that has begun is finished when the player stops, and undone when they walk back.

It replaces an earlier fix for Zero-G only, which used the game's sphere for 0.4 s after the player had been stopped for 0.1 s.

## Measurements

Share of the full speed, there and back, on Windows. "Held" means that the player did not get across.

| Place | Rate | Before | Now |
|---|---|---|---|
| Bar in the canister corridor, `03_water_02`, walking | 60 | 87-90% | 96-97% |
| | 144 | Held | 96-98% |
| | 240 | Held | 97-98% |
| The same, running | 144 | 84-87% | 95-97% |
| | 240 | Held | 96-97% |
| First tank's ring, walking | 144 | 95%, stops for 0.5 s | 99%, no stops |
| Second tank's ring, walking (original game) | 60, 144 | Held | 98-99% |
| Out of an airlock, `06_titan_01`, walking | 144 | Held | No stops |
| Up a ramp, walking | 144 | 86% | 94% |

The way back into an airlock, which the earlier fix did not claim to help, works as well.

## Where there are steps

A scan of the floor around every path of the levels (2.4 million points) finds no steps other than these:

| Height | Where |
|---|---|
| 0.05 m | Door sills in chapters 6, 7, 10 and 11 |
| 0.14 to 0.17 m | Chapter 7, `03_water_02` |
| 0.3 m | Chapter 11, `06_titan_01`, at the airlocks |

The rings of the two tanks in `03_water_02` are octagons: each of their corners is a slope of 45 degrees.

## If another place holds the player up

1. Stand there and note `pos` (see [debug_menu.md](debug_menu.md)). Walk over it at 60 and at 144 frames a second (`fpslimit N`).
2. If it is worse at 144, it is of this kind: see how high the step is. Up to 0.35 m it should already work.
3. If it is the same at both, something solid is in the way: a closed door, a crate, or a wall that cannot be seen. A hole
   in the floor is another matter; see `src/floor_drop_fixes.h`.
