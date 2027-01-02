# Survival compared with the iPad version

Survival is a mode of the iPad game (compared here: version 1.3.11). The Android game that the port runs has only parts of it, so the
port adds the rest and needs the imported iPad files for the arenas, the art and the sounds. Without them there is no Survival.

## What matches and what differs

### The same as on the iPad

| Feature | Notes |
|---|---|
| Arenas and modes | Miner Threat, The Boom Room, Waterworks, No Pressure; Endless and 5 Minutes to Kill |
| Waves | The arenas' own waves; at most 6 enemies alive, or 2 while one of them is a Brute |
| Combo | Counts hits, ends after 6 seconds without one, pays at 10, 20, 30, 40 and 50 hits |
| Points, time and Credits for kills | A Brute killed within a minute pays more |
| Health in Endless | Only from combos: 5, 15, 25, 35 and 100. No slow refill |
| Health in 5 Minutes to Kill | The slow refill of Story (not on Nightmare), 5 seconds after the last hit. Combos pay time instead of health |
| Drops | Ammo and Power Nodes, never Credits. On Normal just as often as on the iPad |
| Bodies | Gone after 2 seconds (Story: 10) |
| On the screen | Clock, combo with the time it has left, Credits and time as they are earned, "+hp" and added seconds at the enemy |
| Sounds | Bonuses, a lost combo, 50 hits, the last 20 seconds, the results page ([below](#sounds)) |
| Results page | Counts up one number after another; a click, key or button shows the rest |
| Restart and Quit | Each asks once, with the texts for Survival. Restart loads the arena again |
| Menus, best results per slot, Credits for Story | Best results are in the iPad's file ([SAVE_FORMAT.md](SAVE_FORMAT.md)) |

### Different on purpose

| Feature | iPad | The port |
|---|---|---|
| Difficulty | Always Normal | That of the slot. It sets the damage taken, the drops and how fast Stasis recharges |
| Health in a run from a Nightmare slot | As in any run | Nothing restores it, as in Story. Combos still pay their Credits |
| Items on the ground | 4; then the oldest goes | 10, as the oldest may be a Power Node |
| Power Nodes from Brutes | Lost with the run | Kept for the Story of the slot |
| Leaving a run with Quit or Restart | Its Credits are lost | They are kept |
| Story after a run | The Credits are added without a word | The same, with a message at the top of the screen |
| Starter kit of an empty slot | No Kinesis | With Kinesis |
| Where enemies appear | Can be right beside the player | At least 7 m away where the arena allows it |
| Wave, kills, score and Credits in a line, and wave messages | None | With Options > General > Survival Stats (`survival_show_stats`); off by default |

### Different, and left so for now

| Feature | iPad | The port |
|---|---|---|
| RIG | No Power Nodes panel | Shows it, as in Story |
| Heavy Pulse Rifle | Can be used if the slot has it | Not in the port |

Not compared: the exact order and moment in which enemies appear. The waves and limits are the iPad's, but the code that runs them is
the port's.

## Bonuses

| Combo | Credits | Endless | 5 Minutes to Kill | Color |
|---:|---:|---:|---:|---|
| 10 hits | 50 | +5 health | +1 s | green |
| 20 hits | 100 | +15 health | +2 s | yellow |
| 30 hits | 500 | +25 health | +5 s | orange |
| 40 hits | 1,000 | +35 health | +10 s | red |
| 50 hits | 5,000 | +100 health | +20 s | white and grey |

Below 10 hits the number is light blue. It beats three times when a level is reached, and all the time from 50 hits on.

Drops of ordinary enemies, from the game's own numbers: 70% on Easy, 60% on Normal, 33% on Hard and Nightmare
(the iPad always uses Normal in Survival). In Story,
34% to 40% of these are Credits; in Survival they are ammo.

## Sounds

The recordings are in the iPad's `ui.fsb` and `environment.fsb`; which one belongs to which event, and how loud it is, is from
`deadspace.fev`. The Sound FX volume applies.

| When | Event | Recording |
|---|---|---|
| Credits for a combo or a Brute, and the end of the results page | `ui/credit_bonus` | `Cash_Register` |
| Added time | `ui/time_bonus` | `timer1` |
| Added health | `ui/health_bonus` | `PROP_DS_RIG_USE_HEALTH_MED_01` |
| A combo of 10 or more ends | `ui/combo_lost` | `store_cancel_01` |
| 50 hits | `ui/combo_max` | `wpn_c_beam_charge_choir` |
| The last 20 seconds of 5 Minutes to Kill, until time is added or up | `props/alarms/alarm_01` | `prop_decon_alarm_01b`, at 0.316 |
| The results page counts | `ui/survival_results` | `Vidiprinter Typeout Sound` |

With `--legacy-audio` there are none: the game's original player cannot play these files.

## The results page

It starts empty. After one second the numbers follow from top to bottom, normal before Uber. Each takes 3 seconds, or 300 ms for each
unit if that is less, and a zero no time. The best results are there at once. There is no Uber Swarm, so its place shows `----`.

## How it works

- `src/survival_mode.*`, `src/survival_mode_core.h`: arenas, waves, combo, score, the menus and the results page. The second file has no
  game code in it and is tested in `tests/survival_mode_tests.cpp`.
- `src/survival_hud.*`, `src/survival_hud_policy.h`: the display. The Android game has the iPad's layout (`HUD_RIG_SURVIVAL`) but
  nothing that fills it.
- `src/survival_sounds.*`: the sounds.

### Rules that are still in the Android game

Some of the game's code asks whether this is Survival (`GameMode::getMode() == 3`). It is told so only in these functions
(`g_survival_rules` in `src/survival_mode.cpp`):

| Function | What it does then |
|---|---|
| `ActionIntroSequenceBrute::start`, `onAnimWindow*` | The Brute in Waterworks does not take over the camera |
| `GameMode::isMode`, called by `Hud` | The questions for Restart and Quit |
| `GameObject::pickRandomCreditsPickup` | No Credits |
| `GameObjectPickup::doSpawnArc` | The limit of items (`Tweaks +0x1084`, which nothing else reads) |
| `ActionDeathSequence::update` | Bodies go sooner |

Everywhere else the answer is Story, because what would follow is missing or done by the port: a results page that is not in the files
(`UI_ENDSCREEN_DEAD_SURVIVAL`), the spawn rules of `GameObjectSpawnZone::onUpdate`, and what is saved and loaded.

### Restart

`GameWorld::restartLevel` and `restartCheckpoint` only put the objects of the level back. The run would go on with its old time and with spawn
points that are gone, which crashes. In Survival, `LayerGameWorld::onFadeOutFinished` therefore loads the arena again for both.

### Difficulty

In Survival, the iPad's `GameObjectPlayable::FromSerialized` sets the difficulty to Normal (`SaveGame::SetDifficulty(0)`). The Android game
still does so where it takes the run for Survival. It is not told that here, so the slot's difficulty stays. On Nightmare,
`updateAutoHealthRefill` does nothing by itself, and `Scheduler::set_heals` turns off the health for combos.

### Credits for Story

The iPad keeps the Credits of finished runs in the slot's Survival file, adds them to the inventory when Story loads
(`FromSerialized`) and clears them when Story saves (`ToSerialized`). The port does the same. The run's Credits are its combo and Brute
bonuses plus a tenth of the total score, in which each hit of the best combo counts 1,000 points.
