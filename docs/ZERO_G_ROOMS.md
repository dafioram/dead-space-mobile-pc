# Zero-G areas

Where the game has no gravity, how it marks those places, and what that changes. Addresses are for the Android
`libDeadSpace.so`. Positions are in metres in the game's own space (`y` is up), as printed by the dev command `pos`.

**How this was checked:** the markers and their bounds were read from the level files, the logic from the code, and the
flags from the running game in every area listed, except that only the first of the six airlocks was gone through.

## Short answers

- Story has **six** Zero-G areas: two in chapter 7, three in chapter 11 and one in chapter 12. Survival has one arena.
- **Zero-G and vacuum are separate.** In Story, only the areas in chapter 11 use up oxygen.
- The room behind the Power Node lock in chapter 7 is Zero-G. It is the second of the two tanks, and optional: no
  objective leads there.
- The final boss is fought **with** gravity. Only the shaft above it is Zero-G.

## Where they are

| Chapter | Level | Area | Marked by | Oxygen |
|---|---|---|---|---|
| 7 | `03_water_02` | Primary Purification Tank | `locator_zerog_128` | Not used |
| 7 | `03_water_02` | Second tank, behind a Power Node lock | `locator_zerog_129` | Not used |
| 11 | `06_titan_01` | Outside, first stretch | Airlocks 1 and 2 | **Used** |
| 11 | `06_titan_01` | Outside, second stretch (the five access points) | Airlocks 3 and 4 | **Used** |
| 11 | `06_titan_01` | Outside, third stretch | Airlocks 5 and 6 | **Used** |
| 12 | `06_titan_reactor_01` | Shaft down to the reactor | `locator_zerog_163` | Not used |
| Survival | `survival_04` | No Pressure, the whole arena | `locator_zerog_128`, `locator_vacuum_enter` | **Used** |

No other Story level has a Zero-G marker. `01_gov_01` and `02_mines_02` contain an audio cue named `enter_zero_g`, but
no marker.

### Extents

| Area | x | y | z | Shape |
|---|---|---|---|---|
| Primary tank | -54.8 to -30.8 | -18 to 20 | -12.1 to 12.9 | A ring about 20 m across, walked on from the inside |
| Second tank | -24 to -2 | -18 to 15 | -154 to -128 | The same. Seven supply boxes |
| Outside, first | | | -64 to -136 | A channel with sloping sides. One oxygen station, at z -95 |
| Outside, second | | | -190 to -262 | The same. One oxygen station, at z -204 |
| Outside, third | | | -340 to -412 | The same. One oxygen station, at z -371 |
| Shaft | -41 to 51 | 21 to 323 | -61 to 48 | Platforms on the walls, from about y 250 down |
| No Pressure | -68 to -15 | -43 to 6 | -434 to -321 | One open deck with two oxygen stations |

The tanks, the shaft and No Pressure have exact bounds in the level file. The areas outside have none; the table gives
the positions of their outer airlock doors.

The second tank is entered through the door at x -2, next to the lock (`GameObjectPowerNodeLock` at -0.2, -6, -143.4).
There is no floor behind its other door, at x -24.

## How the game marks them

`GameWorld +0x388` holds the state of the surroundings as bits:

| Bit | Meaning | Read by |
|---|---|---|
| `0x01` | Zero-G | `GameObject::isInZeroGEnvironment` (`0x178d68`) and others |
| `0x80` | Vacuum: oxygen runs out | `GameObjectPlayable::updateOxygen` |

`GameWorld::getEnvFlag` (`0x21b4bc`), `addEnvFlag` (`0x21b798`) and `removeEnvFlag` (`0x21b774`) access them. Two things
set these bits:

- **A `locator_zerog` box** (`GameObjectLocator`, type 50) sets `0x01` when the player enters and clears it when they
  leave. `locator_vacuum_enter` sets `0x80`.
- **An airlock** (`ScriptAirlock`) sets the bits in its `+0x17c` when its outer door opens. When the airlock returns to
  its idle state, it clears them if the player is on the inner side. Its `EventType` in the level file decides which:

  | `EventType` | Bits |
  |---|---|
  | `script_airlock` | `0x80`, vacuum only |
  | `script_zeroglock` | `0x01`, Zero-G only |
  | `script_zerogairlock` | `0x81`, both. All six in chapter 11 |

`isInZeroGEnvironment` treats the player and other objects differently:

- **The player** is in Zero-G when bit `0x01` is set, wherever they are.
- **Anything else** is when the bit is set, or when it is inside any `locator_zerog` box. So in chapter 11, which has no
  such boxes, nothing outside counts as Zero-G until an outer door has been opened.

## What Zero-G changes

These ask `isInZeroGEnvironment`:

- **The player:** jumping between surfaces (Left Ctrl by default), and staying on walls and ceilings.
- **Enemies:** Slashers follow the surface below them in another way, and Lurker jumps, death sequences and Slasher
  grabs have their own handling. So do severed limbs.
- **Objects:** pickups, supply boxes, and objects held, dropped or thrown with Kinesis.
- **Projectiles:** Line Gun mines and Brute projectiles.
- **Stasis:** starting and ending it.

This list comes from the functions that make the check. Their effects were not all tried in the game.

## Checking it in a running game

With the developer interface (`--dev-dir`, see [debug_menu.md](debug_menu.md)):

```text
peek 0 10          the player's GameWorld
peek WORLD 388     its flags; bit 0 is Zero-G, 0x80 is vacuum
```

Other bits can be set too: the tanks read `3`, the shaft `3`, and outside or in No Pressure `81`.

- Teleporting (`tp`) into a tank or the shaft works like walking in: the boxes notice the player.
- Teleporting **outside in chapter 11 does not**. No airlock was opened, so there is gravity and air. Start between an
  airlock's two doors instead, for example at `-40 -84 -61`, and open the outer one.

## Zero-G in this port

- [ZERO_G_CAMERA.md](ZERO_G_CAMERA.md): looking around while standing on a wall or ceiling
- [ZERO_G_TRAVERSAL.md](ZERO_G_TRAVERSAL.md): getting stuck where one sloped surface meets the next
- `src/high_fps_physics.h`: landing after a jump above 60 FPS
