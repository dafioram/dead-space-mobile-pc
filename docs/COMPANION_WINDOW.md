# Companion window: findings before implementation

Notes for [issue 112](https://github.com/dafioram/dead-space-mobile-pc/issues/112). Measured with a throwaway second
window beside the game on Windows 11 (AMD GPU, one 1080p monitor, both windows windowed). No feature code exists yet.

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
- Opening the window took 150-290 ms. Open it at startup, or accept one hitch when it is turned on in Options.
- Not tested: Linux, macOS, a second monitor, and different refresh rates. SDL usually picks OpenGL on Linux.

## Window events

The main loop and `input::event` do not look at `windowID`. With a second window:

- **Closing the game does not quit.** SDL sends `SDL_QUIT` only when the last window closes. Handle
  `SDL_WINDOWEVENT_CLOSE` on the game window as a quit.
- **Keys pressed while the companion has focus reach the game** (Esc paused it). Filter the companion's events before
  `console::event`, `survival::event` and `input::event`.
- **Focusing the companion stops gameplay input, for controllers too:** `input::frame` captures input only while the
  game window has focus. Mouse capture itself releases and returns correctly.
- The first click on an unfocused window only focuses it (`SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH` is off by default).
- `WS_EX_NOACTIVATE`, set after creation, did not stop a click from taking focus. Plan: treat focus on either window as
  the game being focused, and hand focus back to the game after a tap.
- During gameplay the mouse stays in the game window. Mouse players can click the companion only while paused or
  holding Left Alt. Touch is untested.

## Data

"Live" values were read from a running game; the others were found in code or level files.

| Shown | Source | Status |
|---|---|---|
| Health | player `+0x25c`, `getHealthMax` | Live |
| Oxygen | player `+0x354` (seconds), `getO2Max`; state `+0x34c` is 2 while draining | Live |
| Credits, Power Nodes | inventory `+0x18`, `+0x14` | Live |
| Weapons | slots from player `+0x2d4`, current `+0x2e8`; `Weapon::getAmmoInClip`, `getAmmoPerClip` | Live |
| Reserve ammo | `Inventory::getItemCount(getAmmoType())` | Found |
| Stasis | the Stasis weapon's clip | Live |
| Objective | `GameWorld +0xf4`; text key at `Objective +8`, `+0x3c`; target from `getObjectiveTarget` | Live in Story, none in Survival |
| Survival timer, score, combo | `survival_core::Scheduler` | Already ours |
| Corridors | `PathFinder` nodes and connections | Live |
| Doors | `door::open_outcome` for locks, `GameObjectDoor::isOpen` | Found |
| Items, enemies, oxygen stations | `objs::world_objects` by class | Live |
| Route to the objective | Search the path nodes ourselves | To write |
| Stores | Model name (`intobj_store`) in the level file | Found |
| Benches | | Not found yet |
| Visited areas | The game does not track them. Ours would reset on every load unless we save them. | To write |
| Area names | Not found for single rooms | Drop, or name whole levels only |

Health colours should follow `update_light_bar`: blue above half, yellow down to a quarter, red below.
