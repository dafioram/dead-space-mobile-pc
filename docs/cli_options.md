# Command-line options

Complete reference for all command-line flags accepted by `deadspace` (`deadspace.exe` on Windows).
Run `deadspace --help` (or `-h`) at any time to print the built-in summary for your executable and exit without side effects.

```text
Usage: deadspace [options]
```

> **Renderer selection** (`Legacy` vs. `Native`) is not a command-line flag — switch live with `F8` or in **Options > Graphics** (saved in `userdata/port_settings.ini`). See [RENDERING.md](RENDERING.md).

## Common examples

```powershell
# First run: import an ARM32 Android APK into gamedata/ beside the executable and play
.\deadspace.exe --apk "D:\Games\game.apk"

# Extract/verify an APK into an isolated folder without launching the game
.\deadspace.exe --apk "D:\Games\game.apk" --game-dir "D:\DSM\test-A\gamedata" --import-only

# Play using an isolated game folder and isolated saves/settings
.\deadspace.exe --game-dir "D:\DSM\test-A\gamedata" --data "D:\DSM\test-A\userdata"

# Disposable playtest session: leaves original saves and port_settings.ini untouched
.\deadspace.exe --data "D:\DSM\userdata" --no-save

# Windowed 720p, unlocked frame rate, MSAA off
.\deadspace.exe --windowed --width 1280 --height 720 --fps 0 --msaa 0
```

---

## Help

| Flag | Description |
| --- | --- |
| `-h`, `--help` | Print built-in CLI help to stdout and exit with code `0`. Takes precedence over all other flags and performs no imports, SDL init, profile access, logging, or dumps. |

---

## Game files, imports & profiles

| Flag | Description |
| --- | --- |
| `--apk FILE` | Import a supported ARM32 Android APK (original layouts A–D, legacy ETC2, or Reanimated nested ARM32 with optional HD KTX1 packs). Without `--game-dir`, imports into `gamedata/` beside the executable and starts the game. Not needed if the APK is [next to the executable](APK_IMPORT.md#drop-in-import-no-command-line). Cannot be mixed with `--assets` or `--lib`. Details: [APK_IMPORT.md](APK_IMPORT.md). |
| `--ipa FILE` | Import optional iOS/iPad assets into `<game-dir>/ios_assets/` (iPad 2 HD diffuse and Native specular textures, FSB4 audio banks, and iPad Survival Mode arenas; no Mach-O binaries are executed). Not needed if the IPA is [next to the executable](APK_IMPORT.md#drop-in-import-no-command-line). Cannot be mixed with `--assets` or `--lib`. See [TEXTURE_PACKS.md](TEXTURE_PACKS.md). |
| `--game-dir DIR` | Game-data root (`assets/` + `libDeadSpace.so`) to import into or reuse. Default: `gamedata/` beside the executable. Disables fallback to another installation's files, cannot be mixed with `--assets` or `--lib`, and does not change `--data`. |
| `--import-only` | With `--apk` and/or `--ipa` and an explicit `--game-dir`, extract and verify assets then exit **before** SDL, profile, log, or crash-handler initialization. Only `--apk`, `--ipa`, `--game-dir`, and `-v`/`--verbose` are accepted in this mode. See [Import-only mode](#import-only-mode) and [APK_IMPORT.md](APK_IMPORT.md). |
| `--assets DIR` | Use an explicit extracted assets directory (default: `gamedata/assets/`). Cannot be mixed with `--apk`, `--ipa`, or `--game-dir`. |
| `--lib FILE` | Use an explicit matching `libDeadSpace.so` (default: `gamedata/libDeadSpace.so`). Cannot be mixed with `--apk`, `--ipa`, or `--game-dir`. |
| `--data DIR` | Select the whole userdata root containing saves (`settings.sb`, `AchievementsSave.sb`, `NN_LevelSave.sb`, `NN_CheckpointSave.sb`, `NN_SurvivalSave.sb`) and `port_settings.ini`. Default: `userdata/` beside the executable, or [RecompLauncher's folder](INSTALL.md#saves-with-recomplauncher) when started by it. Do not point `--data` at a nested save subdirectory. |
| `--no-save` | Run on a private temporary copy of the userdata root so original saves and `port_settings.ini` are never modified. Progress and settings changes are discarded on exit. See [Disposable sessions (`--no-save`)](#disposable-sessions---no-save). |
| `--unlock-hard` | Unlock Hard (and Nightmare) difficulty in `settings.sb` via `Settings::unlockHard()` right after settings load (no-op if already unlocked; respects `--no-save`). |
| `--unlock-ng-plus-difficulty` | Open the difficulty selector when starting New Game+ from a completed save slot so you can carry gear/upgrades into a different difficulty (backing out restores the slot's previous difficulty). Applies to this run only and is not saved. To keep it on, set `unlock_ng_plus_difficulty = 1` in `userdata/port_settings.ini` instead (created on first launch; add the line if an older file does not have it). The flag wins over a `0` in the file. |

---

## Display, graphics & audio

| Flag | Description |
| --- | --- |
| `--width W` | Render/window width in pixels (positive integer; invalid values exit with code `2`). Default: desktop width. |
| `--height H` | Render/window height in pixels (positive integer; invalid values exit with code `2`). Default: desktop height. |
| `--windowed` | Start in a resizable window instead of borderless fullscreen. |
| `--fullscreen` | Start in borderless fullscreen. This is now the default; kept for compatibility (logs an informational note). |
| `--companion` | Experimental: open a second window with a map and stats, filling another display if there is one, otherwise as an ordinary window. While it is in view, the RIG button switches its map between close up and the whole level. Details and settings: [COMPANION_WINDOW.md](COMPANION_WINDOW.md). |
| `--companion-window` | The same, always as an ordinary window. |
| `--companion-display N` | The same on display `N` (`1`-`9`; anything else exits with code `2`). If the game is on that display, or it is not connected, the companion is an ordinary window. |
| `--fps N` | Override the frame rate cap for this run (`0` = unlimited). Does not change the saved Frame Rate Limit setting. |
| `--msaa N` | Override the anti-aliasing sample count for this run (`0`, `2`, `4`, or `8`). Does not change the saved Anti-Aliasing setting; **Options > Graphics** shows the level in use, and changing it there saves it. |
| `--native-prep MODE` | Select Native renderer CPU vertex/normal preparation mode: `optimized` (default) or `reference`. Startup-only; does not select the Native renderer or affect Legacy. Invalid modes exit with code `2`. Details: [NATIVE_PREPARATION.md](NATIVE_PREPARATION.md). |
| `--no-native-skinning` | Move the vertices of characters with the game's own ARM code instead of the port's native version, which gives the same result faster. For comparison and troubleshooting; this run only. Details: [NATIVE_PREPARATION.md](NATIVE_PREPARATION.md#skinning). |
| `--atc-textures` | Force original-APK ATC texture decoding instead of ETC2. Normally auto-detected via `gamedata/atc_textures` during APK import; see [APK_IMPORT.md](APK_IMPORT.md#texture-format-notes). |
| `--legacy-audio` | Use the game's original audio player instead of the port's own. Details: [AUDIO_SUBTITLES.md](AUDIO_SUBTITLES.md#the-two-players). |
| `--native-audio` | Explicitly request the default host SDL2 audio mixer (accepted as a no-op). |

---

## Logging & tracing

| Flag | Description |
| --- | --- |
| `-v`, `--verbose` | Enable verbose debug logging (also accepted in `--import-only` mode). |
| `--log FILE` | Write the main log to `FILE` (default: `deadspace.log` beside the executable). The default log of the run before is kept as `deadspace.previous.log`; one written with this option is replaced. |
| `--trace-input` | Log native player and HUD input events. |
| `--trace-jni` | Log JNI lookups and Java method calls. |
| `--gltrace FRAME` | Log host OpenGL calls for displayed frame number `FRAME`. |

---

## Developer options: gameplay, automation & capture

These flags are intended for testing, diagnosis, and automation rather than ordinary play. Always pair state-altering flags with `--no-save` (or a dedicated test `--data` directory).

| Flag | Description |
| --- | --- |
| `--dev DIR` | Enable the file-based developer command interface (`DIR/cmd.txt` input, `DIR/out.txt` output). Full command reference and `tools/dev.py` workflow: [debug_menu.md](debug_menu.md#file-based-developer-interface-advanced). |
| `--level MAP` | Override the next loaded map ID (e.g. `01_gov_02`; not a save editor). Playable map IDs are listed in [debug_menu.md](debug_menu.md#playable-level-ids). An ID that is not in the game's level list is ignored with a warning. |
| `--map FILE` | Play a map file (`NAME.scene.sb`) that is not in the game. Starts in it at once, with the Survival starter kit, and keeps no saves; with `--data` and a folder of its own they are kept there. Exits with code `2` and a message if the map cannot be played. See [CUSTOM_MAPS.md](CUSTOM_MAPS.md). |
| `--survival N` | Debug quick launch: go straight from the title screen into Endless Survival arena `N` (`1` Miner Threat, `2` Boom Room, `3` Waterworks, `4` No Pressure; needs imported iPad assets), with the starter loadout and no save slot (best results go to slot 1). For normal play use **Play → Survival**; `/survival_N` in the console switches arenas. Campaign saves are protected. Invalid values exit with code `2`. |
| `--teleport CLASS[:x;y;z]` | Relocate near the first matching guest object class with an optional `;`-separated offset (default `0;0;1.5`). Quote the argument in shells, e.g. `--teleport "Store:0;0;1.5"`. |
| `--give-weapons` | Grant weapons on the first gameplay frame. |
| `--input SCRIPT` | Run a frame-driven keyboard/mouse input script. Enables test mode and bypasses window-focus checks — do not use for normal manual play. See [Scripted input & capture formats](#scripted-input--capture-formats). |
| `--taps SCRIPT` | Run a frame-driven touch/swipe input script. See [Scripted input & capture formats](#scripted-input--capture-formats). |
| `--ipad-player-model` | Use the player model of the imported iPad IPA. It looks the same and adds the four animations of the Heavy Pulse Rifle, which is not in the game yet. |
| `--exit-frame N` | Exit cleanly after `N` displayed frames. |
| `--shots FRAMES` | Capture comma-separated displayed frame numbers (e.g. `--shots 120,240,360`). |
| `--shot-dir DIR` | Output directory for scripted screenshots (default: `shots/` beside the executable). |

---

## Developer options: dumps & crash testing

| Flag | Description |
| --- | --- |
| `--dump-audio FILE` | Dump streamed game audio (from both guest JNI audio and native host audio) to `FILE`. |
| `--dump-textures DIR` | Dump raw level-0 compressed texture payloads (`.bin`) to `DIR`. |
| `--dump-textures-png` | Decode and dump loaded textures (`8x8` or larger) as 8-bit RGBA PNGs into `mods/textures/_dump/`. Full texture pack workflow: [TEXTURE_PACKS.md](TEXTURE_PACKS.md). |
| `--crash-test` | Intentionally trigger a crash to test crash/minidump reporting. Never use as a troubleshooting toggle during a playthrough. |

---

## Detailed CLI behavior

### Argument validation & exit codes

- **Early validation failures** (exit code `2`, before SDL/profile/log startup):
  - Mixing `--apk`, `--ipa`, or `--game-dir` with `--assets` or `--lib`, omitting their required value, or giving one of them twice.
  - Non-positive or non-integer values for `--width` or `--height`.
  - Invalid values for `--native-prep` (must be `optimized` or `reference`) or `--survival` (must be `1`–`4`).
  - Unsupported flag combinations in `--import-only` mode.
- `--apk`, `--ipa` and `--game-dir` accept their value as the next argument or after an equals sign (`--ipa FILE` or `--ipa=FILE`), in every mode.
- **Unknown flags** are ignored and logged as warnings (`ignoring unknown CLI argument: ...`) in `deadspace.log`. On macOS, LaunchServices `-psn_*` arguments are silently ignored.

### Import-only mode

`--import-only` is designed for scripts, launchers, and isolated APK testing (see [APK_IMPORT.md](APK_IMPORT.md)):

- Requires `--apk` and/or `--ipa` **and** an explicit `--game-dir`.
- Only `--apk`, `--ipa`, `--game-dir`, `--import-only`, and `-v`/`--verbose` are accepted; any other flag exits with code `2`.
- Runs before SDL, game, profile, default log, or crash-handler initialization. Redirect stdout/stderr to save diagnostics.
- **Exit codes:** `0` success (or byte-identical existing data reused), `1` import failure, `2` invalid arguments.

### Disposable sessions (`--no-save`)

`--no-save` **copies the whole userdata root into a private temporary session** (`deadspace-nosave-*` in the OS temporary folder; the active path is logged). The game and port settings both use that copy, leaving original saves, profiles, and `port_settings.ini` untouched.

- Autosaving, checkpoint reloads, and settings changes work normally **inside the temporary copy** during the run. Relaunch with `--no-save` to start from the unchanged original saves again; omit `--no-save` for persistent progress.
- This is not a write-rejection mode: no native save errors are fabricated, and per-file `.bak` backups created inside the copy are disposable.
- Close other game instances before starting if you need a consistent copy; `--no-save` cannot stop another process from writing to the original folder.
- Symlinks, Windows reparse points/junctions, and special files in the source userdata root are rejected rather than risking writes back to real saves. Hard-linked files are copied as independent bytes. If copying fails, startup aborts rather than falling back to the writable original.
- Cleanup on exit is best-effort. A crash or locked file can leave a private `deadspace-nosave-*` directory in the OS temp folder; remove only that session folder when no game process is using it.
- **Scope boundary:** `--no-save` protects writes through the userdata root only — not explicit output paths requested via `--log`, `--dump-audio`, `--dump-textures`, `--dump-textures-png`, or `--apk`/`--ipa`, nor helper scripts that delete a folder before launch (such as `tools/dev.py start --fresh` or `tools/devfresh.sh`).

### Scripted input & capture formats

- **`--input SCRIPT`**: comma-separated `FRAME:NAME:VALUE` entries:
  - Keyboard: `NAME` is an SDL key name (e.g. `W`, `E`, `Left Shift`), `VALUE` is `1` (down) or `0` (up).
  - Mouse buttons: `LMB`, `RMB`, or `MMB` with `1` (down) or `0` (up).
  - Relative mouse motion: `MOUSE` with `dx;dy` (integers, e.g. `120:MOUSE:40;-10`).
  - Mouse wheel: `WHEEL` with integer delta (e.g. `120:WHEEL:1`).
- **`--taps SCRIPT`**: comma-separated `FRAME:X:Y[:HOLD[:DX:DY]]` entries in game screen coordinates. `HOLD` defaults to `4` frames; optional `DX:DY` specifies swipe delta.
- **`--teleport CLASS[:x;y;z]`**: teleports near the first instance of `CLASS` with offset `(x, y, z)` (default `0;0;1.5`). Quote the argument so `;` is not interpreted by your shell.

---

## Related guides

| Topic | Document |
| --- | --- |
| `--dev` file-command interface, in-game `/commands`, debug overlays & playable map IDs | [docs/debug_menu.md](debug_menu.md) |
| APK layouts, `--import-only` policy & `tools/prepare_apk_test.py` | [docs/APK_IMPORT.md](APK_IMPORT.md) |
| `--dump-textures-png`, PNG/KTX1 packs & `--ipa` HD/specular precedence | [docs/TEXTURE_PACKS.md](TEXTURE_PACKS.md) |
| `--native-prep` vertex/normal preparation & validation | [docs/NATIVE_PREPARATION.md](NATIVE_PREPARATION.md) |
| Audio players, sound formats, settings, troubleshooting & subtitles | [docs/AUDIO_SUBTITLES.md](AUDIO_SUBTITLES.md) |
| Save/load reliability, profile locks & recovery | [docs/SAVE_LOAD_RELIABILITY.md](SAVE_LOAD_RELIABILITY.md) |
| Renderers, graphics options & performance tuning | [docs/RENDERING.md](RENDERING.md) |
| `port_settings.ini` options & input internals | [docs/CONTROLS.md](CONTROLS.md) |
