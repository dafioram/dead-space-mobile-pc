# Companion window

Notes for [issue 112](https://github.com/dafioram/dead-space-mobile-pc/issues/112). Measured with a throwaway second
window beside the game on Windows 11 (AMD GPU, one 1080p monitor, both windows windowed).

**Status:** experimental. It opens only with `--companion`, `--companion-window` or `--companion-display N` (see
[cli_options.md](cli_options.md)). Closing it ends it for that run. Options > General has two of its settings, **Turn
Map With You** and **Show Enemies in Story**, which are greyed out while there is no companion window.

## Settings

In `userdata/port_settings.ini`, written there the first time the companion opens. They are read when it opens, so
change them while the game is closed, or `companion_rotate` and `companion_enemies` in Options.

| Setting | Values | |
|---|---|---|
| `companion_fps` | `10` to `60`, default `30` | Updates a second. Never more than the game's own frame rate |
| `companion_rotate` | `0` or `1`, default `0` | `1` turns the map so that the way the player faces is up |
| `companion_enemies` | `0` or `1`, default `0` | `1` shows enemies on the Story map. Survival always shows them |
| `companion_zoom` | `0` (whole level) to `5`, default `3` | Story map. The mouse wheel over the companion changes it too, and so does the [RIG button](#rig-button) |
| `companion_zoom_survival` | `0` to `5`, default `0` | The same for Survival |
| `companion_window` | `x,y,width,height` | The last position as an ordinary window |

## Parts

| File (`src/`) | Part |
|---|---|
| `companion.*`, `companion_policy.h` | The window: opening, placement, events, focus |
| `companion_state.*` | A read-only copy of what is shown, taken for every update |
| `story_info.*` | The chapter and the objective, shared with the RIG and the start menu (`rig_story.*`) |
| `companion_pages.*` | The [page](#page), large and small, for Story and Survival |
| `companion_map.*` | The floor plan, what has been seen of it, the route and the zoom levels. No game access, so tests cover it |
| `companion_map_reader.*` | Copies the floor, doors, objects and enemies out of the game |
| `companion_map_page.*` | Draws the map and its symbols |
| `companion_canvas.*`, `companion_font.*` | Smooth shapes and text. Drawn at twice the size and scaled down, in the game's own font from the player's files |

An update took 0.6-0.75 ms on average, in windows of 810x540 and 1280x800, in Story and Survival. The slowest (11-25
ms) were the first one and the one after a level had loaded. The largest level (`03_water_02`) shown whole in a window
of nearly 1080p took 1.5 ms, before the map and the stats became one page. At 30 updates a second, that comes to 2-5%
of one processor core. Reading the game is only 0.02-0.14 ms of each update. The log has these figures each time the
window closes.

## Drawing

800x500 test window, about 800 shapes, 20 updates a second, on the main thread after the game's buffer swap:

| SDL renderer | Cost per update (average / worst) | Notes |
|---|---|---|
| `direct3d11` | 0.5-1.1 ms / 2.3 ms | No change in the game's frame times. Never touches its GL context. **Use on Windows.** |
| `direct3d` (9) | 0.7 ms / 1.7 ms | Also fine. SDL's default on Windows. |
| `software` | 1.7 ms / 3.2 ms | Safe fallback. Cost grows with window size. |
| `opengl` | 0.6-1.2 ms / 16 ms | Leaves its own GL context current on every update, and stalled with vsync on. Avoid on Windows. |

- Create the renderer without `SDL_RENDERER_PRESENTVSYNC`, so it never waits for the second display.
- After creating the window and after every update, restore the game's GL context if it changed.
- Opening the window took 150-290 ms. It is opened at startup, where that does not show.
- Not tested: Linux (uses OpenGL), macOS (uses Metal), displays with different refresh rates, and unplugging a display
  that is in use.

## Window events

What a second window changes, and how it is handled:

- SDL sends `SDL_QUIT` only when the last window closes. The main loop also quits when the game's window is closed.
- `companion::event` runs first and takes every event of another window, so keys pressed there never reach the game.
- `input::frame` accepts gameplay input only while the game has focus, controllers included. After a click or tap, which
  do nothing else, the companion hands focus back, unless it overlaps the game: raising the game would hide it. Meanwhile, a controller
  keeps playing and what is held on it stays held.
- SDL drops the click that focuses a window. The companion looks for a pressed button when it gets focus instead
  of setting `SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH`, which would make such clicks fire in the game too.
- `WS_EX_NOACTIVATE`, set after creation, did not stop a click from taking focus.
- During gameplay the mouse stays in the game window, so there is nothing to click in the companion. The mouse wheel
  reaches it only while paused or holding Left Alt. Touch is untested.

## Page

There is one page: the map fills the window, and everything else is in its corners. What lies behind text is dimmed.

| Corner | Story | Survival |
|---|---|---|
| Top left | Chapter, objective, distance | Mode, wave, arena, clock, score, best total, kills, Credits earned |
| Bottom left | The weapon in hand, and all the ammo of each other one | The same |
| Top right | Health, Stasis, oxygen | The same |
| Bottom right | Credits, Power Nodes | The enemies' symbols, dimmed for those that are not there |

- **Size:** the corners are always the window's (`page_for` in `companion_state.h`). The large page is at least 1200x1000
  units, the small one 540x360.
- **The small page** is used in windows less than 720 pixels wide or 600 high, times the display's text size (150% is
  1080x900). It has the numbers in a column on the left, down to Credits and Power Nodes (in Survival the Credits of the
  run), and below the map the objective, or Survival's time, wave, kills and score.
- **The map's place** is between the columns. A whole Story level that is much wider than high goes between the
  objective and the weapons instead, over nearly the full width.

- **Oxygen** is a grey infinity sign while there is air. While it is used up or refills, it is the time left, with the
  distance to the nearest station.
- **Other weapons** have one number, clip and extra ammo together: amber below half a clip, red at zero.
- **Left out of the small page:** the weapons that are not in hand, the best total and the next bonus.

## RIG button

During play and in the pause menu, the button bound to the RIG switches the map between close up (the last closer zoom
level) and the whole level. The RIG itself is unchanged: the button still opens it when the companion is closed,
minimized, completely covered by the game or has no map to show, and closes it if it is already open.

While paused and on Survival's results screen, there is no live player to read, so the last picture stays.

## Map

- **Floor:** the real shape, from the level's collision. Floors are the `GameObjectLevel` objects whose collision group
  (`+0x118`) is 1; walls are 2, ceilings 4 and 8. The triangles come from the body's (`+0x58`) shape (`+0xc0`), a
  `btTriangleIndexVertexArray` at `+0x30`. Reading a level takes 1-7 ms, once per load.
- **Outline:** the triangle sides that no other triangle shares.
- **Explored areas** are brighter: whatever floor the player had a clear line to within 14 m, not through closed doors.
  Kept when the same level loads again, but not after changing level or closing the game. In Survival everything
  counts as explored.
- **Other floors** are dimmer, by height difference to the player.
- **Route:** the game's path nodes, linked across lifts, and wherever the network is in separate parts and the floor
  leads straight from one to the other. It ignores locks. Without path nodes near the player or the target, only the
  target and the straight distance are shown.
- **The maze in Chapter 8** (`04_food_01`, "Find your way to the Growth Chambers"): the game's target is its entrance, although
  the exit completes the objective. Past the entrance, the page shows "?" instead of a direction and a distance. No other
  objective has a target at the wrong end.
- **Zero-G rooms:** three have walls that are walked on, which are only lines from above: both tanks in `03_water_02` and
  the shaft in `06_titan_reactor_01`. While the player is in one and the Zero-G flag is set (world `+0x388`, bit 0), the
  map shows just that room from one fixed side (`kRooms` in `companion_map.cpp`). The three stretches outside in
  `06_titan_01` and the No Pressure arena are mostly floor and slopes, and stay as seen from above.
- **Items** appear once the area has been explored. Doors, benches, stores, lifts, Power Node locks and oxygen stations
  always do.
- **Enemies** are always shown in Survival, and in Story only with `companion_enemies = 1`. Otherwise the map says "Enemies hidden".
- **Zoom:** the furthest level shows the whole level and never turns.

## Data

"Live" values were read from a running game; the others were found in code or level files.

| Shown | Source | Status |
|---|---|---|
| Health | player `+0x25c`, `getHealthMax` | Live |
| Oxygen | player `+0x354` (seconds), `getO2Max`; state `+0x34c` is 2 while draining | Live |
| Credits, Power Nodes | inventory `+0x18`, `+0x14` | Live |
| Weapons | slots from player `+0x2d4`, current `+0x2e8`; `Weapon::getAmmoInClip`, `getAmmoPerClip` | Live |
| Extra ammo | `Inventory::getItemCount(getAmmoType())` | Live |
| Its limit | `GameObjectPlayable::getAmmoMaxItemCount` stacks of `Item::getInventoryQuantity`, as in `Inventory::canAddItem` | Live |
| Stasis | the Stasis weapon's clip; `WeaponStasis::getStasisLevel` for the charge that is coming back | Live |
| Objective | `GameWorld +0xf4`; text key at `Objective +8`, `+0x3c`; target from `getObjectiveTarget` | Live in Story, none in Survival |
| Survival timer, score | `survival_core::Scheduler` | Already ours |
| Path nodes | `PathFinder` at world `+0x360` | Live |
| Doors | open: state `+0x1e4` is 4 to 6; locked: `+0x1ec`, `+0x170` or `+0x3c0` set. The state is 0 for doors far away | Live |
| Items, enemies, stations, benches, stores | `objs::world_objects` by class (`Bench` and `Store` have their own) | Live |
| Opened lockers, used locks | `+0x174` (use enabled) is 0 | Live |
| Broken supply boxes | `+0x219` is set | Found |
| Area names | Not found for single rooms | Drop, or name whole levels only |

Health colours should follow `update_light_bar`: blue above half, yellow down to a quarter, red below.
