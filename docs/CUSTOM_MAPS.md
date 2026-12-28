# Playing a map of your own

`--map FILE` starts the game in a map file (`NAME.scene.sb`) that is not part of the game, for example one exported by a level
editor. Your APK, the imported game files and your own saves are not changed.

```powershell
.\deadspace.exe --map "C:\maps\my_corridor.scene.sb"
```

The game starts in the map at once, without the menu. You have the same as in an empty Survival slot: the Plasma Cutter with a spare
clip, the Plasma Saw, Kinesis and Stasis. Checkpoints work until you quit; after that **nothing is kept**. Your control and
graphics settings are used, but changes to them are not kept either.

## Keeping the saves

```powershell
.\deadspace.exe --data mapsaves --map "C:\maps\my_corridor.scene.sb"
```

With `--data` and a folder of its own (it is created), the first start goes into the map too, in the first slot. Later the game starts in
the menu.

- **Coming back:** start with the same `--data` and the same `--map`, and choose **Play**, the slot and **Story**.
- **Another map, or a changed one:** begin in an empty slot, or use another folder. A checkpoint holds positions in the old map.
- A folder that has your own saves is refused.

The end of the map leads to the main menu.

`--map` cannot be combined with `--level` or `--survival`.

## What the map has to contain

- It is a compiled scene, like the files in `gamedata/assets/published/maps`.
- Its objects come from models that are in `gamedata/assets/published/models`. If one is missing, the message names it. New models and
  textures cannot be added this way; for textures see [TEXTURE_PACKS.md](TEXTURE_PACKS.md).
- Its rooms come from an environment model (`env_*.m3g`, `prototype_env_generic.m3g`). The one most of the map is made of is loaded as
  the level's environment, as it is in all of the game's own maps.
- It should have a `player_start`.

These checks do not find every mistake. The game itself trusts its maps, and a map with, for example, a door that lacks an
animation can crash it. `deadspace.log` then has the reason; its last lines name what the game was doing.

## Checking a map

1. The log has a line `--map: a new game starts in ...` with the environment that was chosen.
2. Walk through all of it. **F7** shows the bounds of objects, and **F10** what can be used.
3. Let a checkpoint save, die, and continue: you should be at the checkpoint.
4. Do the same with `--data`, quit, start again with the same options, and continue the slot.
5. Finish the map.

[debug_menu.md](debug_menu.md) has console commands that help, such as `/god` and `/give_all`.

## How it works

The map stands in for the first level, `01_gov_01`. In memory, that level's entry in `published/data/level_index.sb` gets the map's
file and environment and no next level (`src/custom_map.*`). It keeps its id, because the game crashes on a save that names a level it
does not have. The slot therefore says Chapter 1. The game has one rule for that level, that Slashers do not grab the player; it is
switched off with `--map`.
