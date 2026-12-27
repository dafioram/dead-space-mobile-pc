# Save files: format and what is still unknown

Everything here was checked with `tools/sbin.py` against real files (a port-written profile with one slot, plus the
`.bak` copies the game keeps of the previous version of each file) and, where noted, against the symbol names of the
game library. **Sure** means a file and the tool agree in every case seen. **Inferred** means a good argument but no
test yet. **Unknown** means exactly that. Saves and settings are private user data: never commit them; the tests
build their own databases.

## Files

| File | What it holds |
|---|---|
| `settings.sb` | Port/game settings and which of the three profile slots are in use. |
| `AchievementsSave.sb` | Lifetime statistics, 40 achievement flags and one record per level (22, or 26 with the iPad Survival arenas). No slot number: profile-wide. |
| `NN_LevelSave.sb` | The state at the start of a level (`savetype` is `new_level`). `NN` is the slot, 00..02. |
| `NN_CheckpointSave.sb` | The state at the last checkpoint (`savetype` is `checkpoint`); adds the actor and objective records. |
| `NN_SurvivalSave.sb` | The iPad's file for Survival, written by the port: the slot's best results in each arena, and the Credits and Power Nodes waiting for its Story. See [below](#survival-nn_survivalsavesb). |

`settings.sb` has `profile_index`, `profile_active` and `profile00_active`, `profile01_active`, `profile02_active`;
the game library has matching `Settings::setProfileActive`, `isProfileActive`, `setProfileIndex`, `clearProfile`.
Slots 01 and 02 have not been seen yet. The port writes `NAME.bak` (the previous version) before replacing a file, which makes
a free before/after pair: `python tools/sbin.py diff NN_LevelSave.sb`.

## Survival: `NN_SurvivalSave.sb`

The Android library has no code for this file; `src/survival_save.cpp` reads and writes it. All values are int32.

| Where | Key | Meaning |
|---|---|---|
| root | `credits` | Credits waiting for the slot's Story |
| root | `nodes` | Power Nodes waiting for the slot's Story |
| root | `valid` | 1 as soon as anything was saved (iPad: `SaveGame::HasSurvivalData`) |
| root | `type` | iPad only: the mode picked last. Not used by the port, but kept if it is there |
| root | `survival_survival_01` ... `_04` | an object for each arena that was played |
| arena | `endless_best_time` (milliseconds), `endless_best_score`, `endless_best_combo` | best results in Endless |
| arena | `timed_best_score`, `timed_best_combo` | best results in 5 Minutes to Kill |
| arena | `endless_best_kills`, `timed_best_kills` | port only; the iPad does not keep them |

- The arena's object is named `survival_{0}` with the level's id, which is itself `survival_01`: hence the doubled name.
- `credits` and `nodes` are banked together when the run ends, added when the slot's Story is loaded, and set to 0 by the
  Story's next save. The nodes are those picked up in Survival, where every Brute drops one
  (`GameObject::pickRandomPickup`). The iPad's game only ever sets `nodes` to 0, so there they are lost with the run.
- Deleting a slot in the game leaves an empty root object, as on the iPad.
- A damaged file, or one with anything other than the above kinds of values, is left alone: an error is logged, and nothing
  is saved for that slot's Survival until the file is removed or replaced by its `.bak`.

**How sure this is.** The names, types and structure are read from the iPad's code (`SaveGame::SetSurvivalEndlessBestScore`,
`AddSurvivalCredits`, `ClearSurvivalNodes` and others). The same calls made in the Android library, which has the same
serializer, give a file the port reads; and the library loads the port's file and saves it again byte for byte the same.
No file from a real iPad has been seen yet.

**Older versions.** Up to v1.4.1 these values were in `port_settings.ini` (`survival_slot_N_*`, with `N` from 0, and
`survival_pending_credits_slot_N`), and for a short time in development in `NN_SurvivalSave.ini`. Each start takes over what
it finds there: the better result counts (their best time was in seconds), Credits and nodes are added once. The text file is
then renamed to `.ini.bak`.

## Container (SBIN version 2) - sure

All these files use the same container as `layouts.xml.sb`; `tools/sbin.py` documents it at the top.

- Chunks `tag(4) size(4) hash(4) data`, each 4-byte aligned. The **hash is FNV-1** (32 bit: multiply by `0x01000193`,
  then xor the byte) over the data only. There is no whole-file checksum, so an edit needs the DATA hash fixed and
  nothing else.
- The save data is "kind 1" (unstructured) objects: a typed key/value dictionary. The game library names the pieces:
  `Database::addUnstructuredObjectField`, `removeUnstructuredObjectField`, `getUnstructuredObjectFieldCount`.
  An object is `u16 entry count, u16 byte length` and then the entries; an entry is a field definition stored inline
  (`u16 key string + 1, u16 type, u16 offset of its value from the object start, u16 extra`) followed by the value
  padded to an even size. The length field equals the end of the last value in all 188 objects checked.
- Arrays are kind 2: `u16 element type, u16 struct index, u32 count`, then the elements. Elements are 4-byte aligned
  structs when the element type is 16 (for example `item {type, count}`).
- Values hold object references as object indexes, strings as `string index + 1` (0 is none).

### Value types

| Type | Meaning | Status |
|---|---|---|
| 5 | int32 | sure (the game has `TypeConversion::read<int>` / `write<int>`) |
| 6 | uint32 | inferred: the game has `write<unsigned>`, and the type numbers pair up by size (1/2, 3/4, 5/6, 7/8). Used for `clip`, `upgrade_level_*`, `item_count` |
| 9 | bool / int8 | sure it is one byte (`signed char`); only 0 and 1 seen |
| 10 | float | sure |
| 13 | string | sure |
| 15 | object reference | sure |
| 16 / 17 | struct elements / array reference | sure (used by layouts) |
| 1-4, 7, 8, 11, 12, 18-20 | sizes are in the tool's table; meanings unknown | never seen in a save |

### What the leftover bytes are - sure, and nothing is unexplained

`sbin.py verify --coverage` accounts for every byte of DATA in all four files:

- DATA starts with `00 00 04 00`: an **empty object** (count 0, length 4), a placeholder so no real object sits at
  offset 0.
- Gaps between objects are alignment padding filled with `0xCD` (uninitialised memory; not zero).
- `AchievementsSave.sb` contains **abandoned copies** of its root object, one per key added, each 12 bytes longer than the last
  (1, 7, 8, ... 12 entries). The game reallocated the object each time a statistic was first recorded and never
  compacted the file. The order of the newest keys is the order they first happened. The level and checkpoint saves and the
  settings are compacted (`SaveGame::compact`).
- `AchievementsSave.sb` also has 66 objects nothing points to: 3 per level entry, 22 entries (78 with 26 entries). This is a retail bug in
  `AchievementData::saveData` (`0x1fe600`): its nested `level` (`0..21`) / `difficulty` (`0..3`) loop writes all 4
  `{level, difficulty, complete}` objects into the same array slot `levelCompletes[level]` instead of appending,
  overwriting `difficulty` `0`, `1`, and `2` with `3` (`DIFF_NIGHT`) and leaving `22 × 3 = 66` orphaned objects behind.

`extra` (the last u16 of every field definition, here and in the layout FIEL chunk) is 0 in every entry seen. Its
purpose is **unknown**.

## Vocabulary

Names are exactly as stored. Meanings are what the key name and the game's own function names suggest unless marked.

**Level and checkpoint saves** (same shape; the checkpoint's `actors` and `objectives` are filled, the level save's are empty)

- Root keys: `player`, `dlc_modules`, `tutorials_seen`, `upgrades`, `bench_purchases`, `current_level`, `actors`,
  `objectives`, `triggers`, `misc`.
- `current_level`: `level_id` (string, for example `03_water_02`), `savetype` (`new_level` or `checkpoint`; other values
  **unknown**), `next_actor_id` (counter behind the generated actor names `uan_NNNN`), `cheat_game` (1 when the game was started by a
  debug option such as a level jump), `demo_game`. In a finished game `level_id` is an empty
  string until New Game+ is started (`markLevelEnd` writes the next level, and there is none).
- `misc`: `difficulty` (string; `SOFT` seen in saves; `SaveGame::getDifficultyString` / `getDifficulty` in the game
  library map `-1=NONE`, `0=NORMAL` (Medium), `1=HARD`, `2=SOFT` (Easy), `3=DIFF_NIGHT` (Nightmare) — see
  [DIFFICULTY_AND_HEALTH.md](DIFFICULTY_AND_HEALTH.md)), `time` and `level_time` (int32 milliseconds;
  **unknown** whether `level_time` restarts per level - both were equal, probably because the test profile jumped
  levels), `gameCompleted` (bool; read by `LayerMainMenu` / `ProfileButton` for completed-slot New Game+ flow),
  `nonPlasmaCutterUsed`, `plus` (new game plus).
- `player`: `transform` (12 floats: a 3x3 basis in rows, then the position in the last three - **inferred** from
  `SaveGame::serializeTransform`/`deserializeTransform` and a diff after moving), `hp` (float), `upgrade_level_health`,
  `upgrade_level_o2`, `upgrade_level_rig` (uint32), `telekinesis_available`, `plasmasaw_available`, `tutorial_flags` (int32 bit
  mask, **unknown** bit meanings), `weapons` and `inventory`.
- `player.weapons`: `plasmacutter`, `ripper`, `linegun`, `corer`, `stasis`, each with `clip` (uint32), `available`, `altmode`,
  `current`. `player.inventory`: `credits`, `nodes` (int32) and `items`, an array of `{type, count}` (ammo stacks).
  `clip` is what is loaded; the spare rounds are only in `items`, and one gun can have several stacks there.
- **Heavy Pulse Rifle (iPad only):** the iPad program saves a sixth weapon, `player.weapons.burst_rifle`, with the same four
  fields (`GameObjectPlayable::ToSerialized` / `FromSerialized` go through six weapon slots; the rifle is at player `+0x2e4`,
  between the Corer and Stasis). There are two ways to get it. The Store sells it for 200,000 Credits
  (item type 0, `Item::GetStoreCost`), which `GameObjectPlayable::Pickup` records in that slot only. It was also a
  real-money purchase, kept for all slots in the `dlc_modules` of `settings.sb`: `GameObjectPlayable::CheckDLCModules`
  gives the gun to a player who does not have it yet when `Settings::IsModuleUnlocked("burst_rifle")` finds it there. The Android library has the names `burst_rifle` and `ICON_BURST` left in it but no such
  weapon, and its `+0x2e4` is Stasis, so writing the entry into an Android save does not add the gun. From the
  programs' code; no iPad save with the rifle has been seen.
- `bench_purchases`: 6 arrays of `BTN_*` strings (`BTN_CAP1`, `BTN_DMG1`, `BTN_REL1`, `BTN_DUR1`, `BTN_HP1`, ...); the index
  is `Bench::UpgradeType` (`SaveGame::getBenchPurchases`): 0 Plasma Cutter, 1 Ripper, 2 Line Gun, 3 Corer, 4 Stasis,
  5 RIG. **Sure** for all but Stasis, whose list was always empty (it is the one left over). `BTN_BLANKn` are the empty
  nodes of a tree. `upgrades` is 6 empty arrays here; its purpose is **unknown**.
- Limits of the game, read from its running tweaks and code: clips hold 10 / 8 / 5 / 1 rounds (Plasma Cutter, Ripper,
  Line Gun, Corer) plus 2 / 2 / 1 / 1 per `BTN_CAPn`; ammo stacks hold 15 / 7 / 6 / 4, with room for one stack plus one
  per `BTN_CAPn`; health is 200 plus 25 per `BTN_HPn`. `upgrade_level_health` (0..4) and `upgrade_level_o2` (0..2) equal the
  number of `BTN_HPn` / `BTN_AIRn` bought; `upgrade_level_rig` (0..3) is the suit from the Store.
- A level save made before the player first appears has an empty `player`.
- `actors`: a dictionary keyed by actor name; entries use `destroyed`, `locked`, `state` (int32), `transform`,
  `recreate_type`, `item_type`, `item_count`. The writers are `GameObject::setActorRecordDestroyed`, `setActorRecordOwner`,
  `setActorRecordRecreateType` and `SaveGame::getActorRecord`. **Unknown:** the meaning of `state` values.
- `objectives`: a dictionary keyed by objective name with a `state` of 0, 1 or 2 (**inferred**: inactive, active, done).
- `triggers` is an array; `SaveGame::getTrigger(int, string&, string&, int&)` suggests four fields. Empty so far.
- `dlc_modules` (`markDLCModuleApplied`) and `tutorials_seen` were empty.

**AchievementsSave.sb**

- Counters, int32 each: `kinesisHits`, `limbDismemberments`, `powerNodesFound`, `meleeKills`, `creditsSpent`, `grabBreaks`,
  and arrays `enemyKills`, `enemyHits`, `enemyStomps`, `enemyDecapitations` (9 slots, indexed by the game's `EnemyType`)
  and `weaponHits`, `weaponKills` (7 slots, `WeaponType`). The register calls are `AchievementData::registerKill`,
  `registerHit`, `registerStompKill`, `registerDecapitation`, ... Gun and Stasis
  hits count once per enemy and weapon, not per shot; every saw hit counts.
- Index tables, **sure** (`getEnemyType` / `getWeaponType` of each class; they also fit a real file):

  | Index | `WeaponType` | `EnemyType` |
  |---|---|---|
  | 0 | none: not counted | not counted: Brute, Swarm and the boss |
  | 1 | Stasis | Lurker |
  | 2 | Plasma Saw (kills include severing a limb to break a grab) | - |
  | 3 | Plasma Cutter | Slasher |
  | 4 | Ripper | - |
  | 5 | Line Gun | Pregnant |
  | 6 | Corer | - |
  | 7 | | Exploder |
  | 8 | | - |

  No enemy returns 2, 4, 6 or 8; Enhanced enemies share the number of the normal ones. **Inferred:** those were meant
  for the Enhanced versions.
- `enemyHits` and `weaponHits` **overlap**, a retail bug: in memory `enemyHits` (`AchievementData + 0xa0`) has room for 7
  counters but is used and saved as 9, so its last two are `weaponHits[0]` and `[1]` (`+0xbc`). In every file
  `enemyHits[7]` = `weaponHits[0]` = Exploder hits, and `enemyHits[8]` = `weaponHits[1]` = Stasis hits. No achievement is
  affected: the only ones that count hits are the three Stasis ones (`weaponHits[1]`), and no enemy adds to that slot. The
  kill counters do not overlap.
- `levelCompletes`: in memory (`AchievementData::loadAchievementList`, `0x203090`), a `22 × 4` boolean table sized to
  `MapIndexData` (17 campaign maps `0..16` plus 5 non-campaign entries) by the 4 `SaveGame::Difficulty` indices
  (`0=NORMAL`, `1=HARD`, `2=SOFT`, `3=DIFF_NIGHT`), updated by `markLevelCompleted(level, difficulty)`. On disk, the
  retail `AchievementData::saveData` bug above overwrites each `levelCompletes[level]` slot with each difficulty in
  turn, leaving 22 referenced records all with `difficulty = 3` (`DIFF_NIGHT`) and 66 unreferenced objects for
  difficulties `0..2`. With the iPad Survival arenas the level index has 4 more levels, so there are 26 records;
  `loadData` stops at the number of levels it knows, so an Android-only install loads such a file safely. Unlocked
  achievements are unaffected across restarts because they evaluate while the table is in memory and persist
  separately in `achievementCompletes`.
- `achievementCompletes`: 40 records `{name, complete}` (`markAchievementCompleted`).

**settings.sb**: `brightness`, `sfx_volume`, `music_volume`, `sensitivity` (floats), `language`, `profile_index`,
`profile_active`, `profile00_active`..`profile02_active`, `launched_with_active_profile`, `subtitles_enabled`,
`tutorials_enabled`, `auto_reload`, `y_flipped`, `aim_toggle_insted_hold` (sic), `alt_fire_toggle_mode` (int32, 0
seen). From the game library (`Settings::unlockHard`, `Settings::unlockedHard`, `Settings::unlockedNewgamePlus`,
checked by `LayerDifficulty::stateTransition`), three additional bool keys are written when unlocked (absent in a fresh
file, not yet verified against a completed save): `hard_unlocked`, `notified_hard_unlocked`, and `plus_unlocked`.
Launching the port with `--unlock-hard` invokes the game's own `Settings::unlockHard()` and
`Settings::clearNotifiedUnlockedHard()` right after `Settings::load()` (no-op if already unlocked; respects `--no-save`).

## Still open

1. `extra`; types 1-4, 7, 8, 11, 12, 18-20; whether 6 is really unsigned (edit a value above 2^31 and look at what the game does).
2. The enum values behind `state`, objective states, `tutorial_flags` and `savetype`. Two ways in: diff a save after one
   deliberate change, or read the game's own code (the actor-record functions).
3. What the game does with slots 01 and 02, with a missing key, and with a type it does not expect.
4. Whether an Android-origin save and a port-written one differ in anything but values.

## Tools

```
python tools/sbin.py dump FILE [PATH] [--types]          tree, or one subtree
python tools/sbin.py diff A [B] [--types]                semantic diff of files or dirs (default: .bak against current)
python tools/sbin.py verify FILE... [--coverage]         hashes, lengths, references, unexplained bytes
python tools/sbin.py census FILE_OR_DIR... [--by-leaf]   schema paths (or leaf names), types and value ranges
python tools/save.py [FOLDER] [--all]                    missing achievements and what each slot holds (read-only)
python tools/save.py [FOLDER] --check                    values that do not make sense, for example after an edit
python tools/sbin.py set FILE PATH=VALUE... -o OUT       change scalar values in place (same size; fixes the hash)
```
Work on copies, load them with `--no-save`, and run `verify` before using a file.
