# Installation, saves and requirements

Detailed install notes. The short version is in the [README](../README.md). Command-line flags are listed in [cli_options.md](cli_options.md); building from source is in [BUILD.md](BUILD.md).

## Installing (Windows)

Download and extract the Windows portable ZIP (`deadspace-TAG-windows-x86_64-portable.zip`) from the
[Releases](../../../releases) page into a new writable folder, keeping its documentation and dependency
notices. `deadspace.exe` is statically linked and needs no separate SDL2 or MinGW runtime DLLs. Allow
about 400 MB for the imported stock game (or ~750 MB with a Reanimated HD texture pack), plus extra free
space for staged extraction.

Then [add your game files](#adding-your-game-files) and start `deadspace.exe`.

Windows may warn that `deadspace.exe` is from an unknown publisher: it is not code-signed.

- **Updating**: back up the complete `userdata` folder first, with the game closed, then replace
  `deadspace.exe` (and updated docs/notices) in your folder. Your `gamedata/`, `userdata/`, and
  `mods/textures/` are preserved.
- **Which APK**: original-layout ARM32 APKs (A–D) and Reanimated nested ARM32 APKs (including optional
  HD KTX1 texture packs staged into `gamedata/texture_hd/` and toggled via Options > Graphics > Texture
  Packs) are supported. ARM64-only APKs without a supported ARM32 game core are refused before extraction.
  See [APK import and isolated tests](APK_IMPORT.md) and the [exact-copy inventory](ANDROID_ASSET_SUPPORT.md).
- **Where things are** (all inside the extracted folder): `userdata/` saves and `port_settings.ini`,
  `gamedata/` the imported game files (and `gamedata/texture_hd/` when imported from a Reanimated APK),
  `mods/textures/` custom PNG/KTX texture packs (see [Texture packs and modding guide](TEXTURE_PACKS.md)),
  `deadspace.log` the last run's log and `deadspace.previous.log` the one before it.
- **Testing multiple APKs**: to keep game data and saves separate, use `--import-only`, `--game-dir` and
  `--data` as described in [APK import and isolated tests](APK_IMPORT.md). Those test folders contain game
  assets: never distribute them.

### Legacy Windows installer (older releases)

Older releases also included `DeadSpaceMobilePCPort-TAG-Setup.exe`. If you installed an earlier release
with that installer, you can either uninstall via Settings > Apps > Installed apps > *Dead Space Mobile PC
Port* (choosing to keep your saves) or copy your `userdata/` folder into a fresh portable extraction.

### Requirements

Windows 10 or 11, 64-bit; a graphics card and driver with OpenGL 3.0 or newer for the Native renderer
(Legacy is available in Options > Graphics). Use a driver providing desktop OpenGL compatibility support;
some Native enhancements require additional capabilities. Allow about 400 MB for the imported stock game
(or ~750 MB with an HD pack), plus space for your APK, staged imports, saves and any texture packs. A
controller is optional: any pad SDL recognises works, with the Dead Space remake's layout by default.

## Installing (Linux)

Linux **x86-64** and **ARM64 (`aarch64`)** portable builds are available on the
[Releases](../../../releases) page; you do not need Wine or the Windows executable. Both Linux archives
are built on Debian 12 (`glibc 2.36+`); the ARM64 build supports 4 KiB, 16 KiB and 64 KiB host page sizes.

1. Download `deadspace-TAG-linux-x86_64-portable.zip` (x86-64) or `deadspace-TAG-linux-aarch64-portable.zip`
   (ARM64) and extract it into a writable folder.
2. Install the host SDL2, desktop OpenGL, zlib and C++ runtime libraries. For example, on
   Debian/Ubuntu:

   ```sh
   sudo apt install libsdl2-2.0-0 libgl1 zlib1g libstdc++6
   ```

3. Put your APK (and optional IPA) next to `deadspace` as described in
   [Adding your game files](#adding-your-game-files), allow `deadspace` to run as a program (file
   properties, or `chmod +x`) and start it, or open a terminal in the extracted folder and run:

   ```sh
   chmod +x deadspace
   ./deadspace --apk "$HOME/Games/game.apk"  # first run: supply your own APK
   ./deadspace                               # subsequent runs
   ```

The Linux ZIP is not an AppImage or a fully static binary; it needs compatible host libraries
and a working desktop OpenGL driver. If your distribution's runtime is older than Debian 12 (`glibc 2.36`),
see [Building from source](BUILD.md#linux-x86-64-and-arm64) to build against your system's libraries.
Controls and game-data/profile options are the same as on Windows. By default, `gamedata/`,
`userdata/` and mods live beside the extracted executable.

## Installing (macOS — Apple Silicon)

Native **Apple Silicon (`arm64`)** portable builds are available on the [Releases](../../../releases) page
for **macOS 15 (Sequoia) or newer**. Intel Macs and Rosetta 2 are not supported. Homebrew is not required:
SDL2 is bundled inside `lib/` next to `deadspace`.

1. Download `deadspace-TAG-macos-arm64-portable.zip` and extract it into a writable folder (for example
   `~/Games/deadspace`).
2. Open **Terminal** in that folder, clear the Gatekeeper quarantine attribute (the binary is ad-hoc signed,
   not Apple Developer notarized), and ensure `deadspace` is executable:

   ```sh
   xattr -dr com.apple.quarantine .
   chmod +x deadspace
   ```

3. Import your own APK on first run (or place the `.apk`, and an optional `.ipa`, beside `deadspace`):

   ```sh
   ./deadspace --apk "$HOME/Games/game.apk"  # first run: imports into gamedata/
   ./deadspace                               # subsequent runs
   ```

macOS builds use **OpenGL 4.1 Core Profile** with the **Native renderer** enabled by default (bloom,
ambient occlusion, dynamic lights, shadows, MSAA, HD texture packs, controls, and audio). Press `F8` or
use **Options > Graphics** to switch live between **Native** and **Legacy** pass-through mode. See
[MACOS_PLAYTEST.md](MACOS_PLAYTEST.md) for macOS-specific details and troubleshooting.

## Adding your game files

| Your Game Files | Base Game | Survival Mode (Beta) |
| --- | :---: | :---: |
| **Android APK only** *(original ARM32 or Reanimated)* | ✅ | ❌ |
| **Android APK + iPad IPA** | ✅ | ✅ |
| **iOS / iPad IPA only** *(no Android APK)* | ❌ | ❌ |

- **Base Game:** Story Mode, Chapter Select, Nightmare difficulty, and New Game+. *(The Android ARM32 APK is
  always required.)*
- **Survival Mode (Beta):** All 4 iPad arenas (*Miner Threat*, *The Boom Room*, *Waterworks*, *No Pressure*) in
  **Endless** and **5 Minutes to Kill** modes, with personal bests, earned credits and Power Nodes banking into your Story
  save, and iPad HD assets.
- **Coming later:** **Heavy Pulse Rifle (Heavy Plasma Gun)** support is planned for a future release (not included
  in v1.4).

No command line is needed; this works the same on Windows, Linux (including handhelds) and macOS:

1. Put your Dead Space Android APK next to the `deadspace` executable.
2. Optional: put your iPad IPA there too.
3. Start the game. The first start imports the APK, then the IPA, and takes longer than usual before the
   window appears.

**Adding the IPA later:** put it next to the executable of an install that already works and start the game.
Only the iPad assets are added (`gamedata/ios_assets/`); your game data and saves are not touched.

- File names do not matter, and neither does the case of `.apk` / `.ipa`. Keep only one `.apk` (and at most one
  `.ipa`) in the folder: if there are several, the first by name is imported and the others are ignored.
  `deadspace.log` records which file was used.
- Each file is imported once. You can delete both afterwards. To import a different IPA, close the game, delete
  `gamedata/ios_assets/` and put the new IPA next to the executable.
- If the IPA cannot be imported, the game says so and starts without it.

Or pass the files on the command line (nothing next to the executable is picked up with `--apk`, `--game-dir` or
`--assets`):

```powershell
.\deadspace.exe --apk "D:\Games\game.apk"  # first run: imports into gamedata/
.\deadspace.exe --ipa "D:\Games\game.ipa"  # optional: adds Survival Mode and iPad HD assets
.\deadspace.exe                            # afterwards
```

## Saves with RecompLauncher

RecompLauncher keeps the game's saves in `recompdata/userdata/` inside the game's folder, with or without Easy Setup.

Up to v1.4, starting with Easy Setup skipped saved to `userdata/` beside the executable instead. Turning Easy Setup on
later then showed an empty game, although the old saves were still there. Now the game keeps using the old folder while it
has a game in it, with or without Easy Setup. RecompLauncher does not back up the old folder, so it is best to move it:

1. Close the game. Copy both folders somewhere safe.
2. Replace `recompdata/userdata/` with `userdata/`, then rename the old `userdata/`.

If you already started a game with Easy Setup too, there are two sets of saves: with Easy Setup the game uses the
launcher's folder, without it the old one, as in v1.4. The steps above make both use the old saves; the two cannot be
merged. A `--data` folder of your own always wins.

## Saves and backups

By default, saves and port settings live in `userdata/` beside the executable. `--data DIR` selects
another **whole userdata root**, including `port_settings.ini`; it does not select game assets. A fresh
portable folder does not migrate an existing profile. Under RecompLauncher they live in
[its own folder](#saves-with-recomplauncher).

- Close the game before backing up or copying the **entire** userdata folder. Keep a separate copy
  before updating, changing APKs or trying developer commands; do not mix individual checkpoint,
  level or `.bak` files from different snapshots.
- Normal saving uses checked per-file atomic replacement and previous-file `.bak` backups. Backups are
  not a coordinated whole-profile backup and are not restored automatically.
- If a save or the settings cannot be written while you play (the disk is full, or the folder is protected), the
  game says so at the top of the screen and keeps the older file. Free some space or make the folder writable, then
  save again before you quit.
- `--no-save` plays on a temporary copy and discards progress on exit. **Omit it when you want to keep
  progress.** See [Command-line options (`--no-save`)](cli_options.md#disposable-sessions---no-save).
- Do not run multiple builds against the same profile, including older builds that do not respect
  the profile lock.

Guarantees, log lines (`[save-io]` / `[save-load]`) and recovery cautions are in
[save/load reliability](SAVE_LOAD_RELIABILITY.md).
