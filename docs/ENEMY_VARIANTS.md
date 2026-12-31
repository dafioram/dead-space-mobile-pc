# Enemy variants: normal and Uber

Five Necromorphs come in a normal and a tougher version. The game calls the tougher one **Uber**; the player guide and
[SAVE_FORMAT.md](SAVE_FORMAT.md) say "Enhanced". There is no third tier. Addresses are for the Android
`libDeadSpace.so`; offsets such as `+0x85c` are into the tuning singleton (`Tweaks::get`, `0x22f7b8`, the one
[DIFFICULTY_AND_HEALTH.md](DIFFICULTY_AND_HEALTH.md) calls `GameConstants`).

**How this was checked:** each type was spawned in the Android game and its body-part values read from memory. Attack and
grab values were read from the same running game, and their meaning from the code that uses them. The iPad program's
own defaults for all of them are the same.

## Types

`GameObject::isUber` (vtable slot `0x38`) compares the type at `GameObject +0x28`:

| Enemy | Normal type | Uber type | Uber skin |
|---|---:|---:|---|
| Brute | `0x19` (25) | `0x1a` (26) | `texture_brute_uber.m3g` |
| Exploder | `0x1b` (27) | `0x1c` (28) | `texture_exploder_uber.m3g` |
| Lurker | `0x1d` (29) | `0x1e` (30) | `texture_lurker_uber.m3g` |
| Pregnant | `0x1f` (31) | `0x20` (32) | `texture_pregnant_uber.m3g` |
| Slasher | `0x22` (34) | `0x24` (36) | `texture_slasher_uber.m3g` |

Type `0x23` (35) is `TYPE_SLASHER_PLAY_DEAD`, a sleeping Slasher with the normal Slasher's health. The Swarm (`0x21`) and
the boss (`0x18`) have no Uber version. The model is the same for both; only the skin and the numbers below differ.

To spawn one, use the console, for example `/spawn_uber_slasher` or `/spawn_uber_brute_2`, or the dev command `spawn` with the type
number, for example `spawn 36`.

## Health

Each enemy has a body and several limbs. `DismembermentComponent::init` (`0x11dd14`) passes an "is Uber" flag to that
enemy's own setup, which fills in three numbers for each part (`DamageZone`: `+0` health, `+4` share, `+8` loss):

| Enemy | Body health: normal | Uber |
|---|---:|---:|
| Slasher | 100 | 200 |
| Lurker | 100 | 200 |
| Exploder | 100 | 200 |
| Pregnant | 200 | 300 |
| Brute | 750 | 1,000 |

`GameObjectNecromorph::onDamageReceived` (`0x16da18`) takes a limb hit off the limb, never more than the limb has left.
The body also loses that amount times the limb's *share*, and when the limb comes off, its *loss* on top.

| Limb (health / share / loss) | Normal | Uber |
|---|---|---|
| Slasher arms | 10 / 2 / 25 | 10 / 3 / 10 |
| Slasher legs | 10 / 2 / 10 | 10 / 3 / 10 |
| Slasher head | 10 / 2 / 30 | 10 / 2 / 20 |
| Lurker tentacles | 10 / 2 / 15 | 20 / 2 / 20 |
| Exploder leg | 10 / 2 / 10 | 10 / 3 / 10 |
| Exploder arm and sack | 10 / 2 / 25 | 10 / 3 / 10 |
| Pregnant arms | 20 / 2 / 25 | 30 / 2 / 25 |
| Pregnant legs | 10 / 2 / 10 | 10 / 2 / 10 |
| Brute arms and legs | 175 / 0 / 75 | 250 / 0 / 125 |

Only the Slasher has a head that comes off (`getDamageZoneHead` returns -1 for the others).

So most Uber limbs come off as easily as normal ones, but the body can lose more of them. A Brute's body loses nothing
while a limb is being damaged, only when it comes off.

## Damage to the player

These are before difficulty and suit armor (see [DIFFICULTY_AND_HEALTH.md](DIFFICULTY_AND_HEALTH.md)). The player starts
with 200 health.

| Attack | Normal | Uber | Fields |
|---|---:|---:|---|
| Slasher swing | 50 | 75 | `+0x4b4`, `+0x4bc` |
| Exploder, first melee attack | 20 | 30 | `+0x6c4`, `+0x6d0` |
| Exploder, second melee attack | 50 | 75 | `+0x6c0`, `+0x6cc` |
| Pregnant swing | 30 | 60 | `+0x730`, `+0x734` |
| Brute, two melee attacks | 50 and 75 | 75 and 100 | `+0x5f8`, `+0x5fc`; `+0x600`, `+0x604` |
| Brute charge | 75 | 100 | `+0x5d0`, `+0x5d4` |
| Brute projectile | 25 | 50 | `+0x618`, `+0x61c` |
| Lurker spike, each | 20 | 20 | `+0x574` |
| Grab, per second | 10 | 20 | `+0xbc8`, `+0xbcc` and `+0xba4`, `+0xba8` |

- **Lurker:** its spikes have no Uber check, so an Uber Lurker is tougher but its shots are not stronger.
- **Grabs:** `GameObjectPlayable::updateGrapple` moves to the grab's second stage after 2,000 ms, or 1,000 ms for an Uber
  (`+0xb9c`, `+0xba0`). Each button press sets a 250 ms timer, or 200 ms for an Uber (`+0xbc0`, `+0xbc4`). **Inferred:**
  an Uber has to be fought off with faster presses.
- **Headless attack (retail bug, fixed in the port):** a Slasher that has lost its head but not its legs swings blindly
  (`ai::ActionHeadlessRage`). The attack is set up with 7.5 damage, or 15 for an Uber (`+0x4c0`, `+0x4b8`), but the code
  that lands the hit (`0x15c168`) has the two the other way round, so in the original game a normal Slasher hits for 15 and
  an Uber for 7.5. The port turns that one branch round (`src/headless_damage.cpp`): 7.5 for a normal Slasher, 15 for an
  Uber. Both were measured in the game on Normal difficulty, before and after.

## Where Ubers appear

Spawn zones for Uber enemies, by level. A zone can spawn more than one enemy, or none, so these are not enemy counts. The
levels before Chapter 6 and the final boss level have none. The iPad's Story levels have the same zones.

| Level | Slasher | Lurker | Exploder | Pregnant | Brute |
|---|---:|---:|---:|---:|---:|
| `03_water_01` | 13 | 3 | - | - | - |
| `03_water_02` | 11 | - | 9 | - | - |
| `03_water_03` | 3 | - | - | - | - |
| `04_food_01` | 6 | - | 16 | - | - |
| `04_food_02` | 9 | - | 4 | 5 | 1 |
| `04_food_03` | 4 | 2 | - | - | - |
| `05_tube_01` | 4 | 2 | 8 | 3 | - |
| `05_tube_03` | 4 | 3 | 6 | 1 | - |
| `06_titan_01` | 5 | 3 | 4 | - | 4 |

The only zone for a normal Brute is in `03_water_01`. All four iPad Survival arenas have Uber zones too.

## Names

- `achievements.sb` calls them `super_slasher`, `super_lurker`, `super_exploder` and `super_pregnant`. **Inferred:** an older
  name for Uber.
- The iPad's high-resolution files include `texture_super_brute.m3g` and `texture_super_lurker.m3g`, which neither program
  nor any other game file mentions. The Lurker one is identical to `texture_lurker_uber.m3g`. The Brute one is four times
  the file size of that folder's `texture_brute_uber.m3g`; the two pictures have not been compared.
