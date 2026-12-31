# Dead Space (2011 mobile) — native PC port

An unofficial, fan-made port of EA / IronMonkey's 2011 Android game *Dead Space* (set between *Dead Space*
and *Dead Space 2*) for Windows (x86-64), Linux (x86-64 and ARM64), and macOS (Apple Silicon, macOS 15+).
This project is a high-level
emulation (HLE) binary loader (often called an Android `.so` loader or compatibility wrapper), paired with
the **dynarmic** CPU JIT and a custom PC enhancement layer built on SDL2 and desktop OpenGL — no full
Android emulator needed. It runs the game's original 32-bit ARM code directly and includes patches to fix
problems in the original engine.

**No game data is included.** You need your own copy of the Android game as an APK file, and no link to
one is provided. This project is not affiliated with or endorsed by Electronic Arts; Dead Space is a
trademark of Electronic Arts Inc.

This README describes current `main`. Downloaded releases contain the code from their tagged commit,
which may be older; check the release notes and the included `BUILD_INFO.txt`.

## Highlights

- A real PC experience, not a touch interface mapped to a mouse
- Full keyboard + mouse and controller support
- Game is complete
- Surround sound audio
- New Game+, with an optional difficulty selector (`unlock_ng_plus_difficulty = 1` in `userdata/port_settings.ini`)
- Nightmare difficulty (Hard without health regeneration), unlocked together with Hard
- Chapter Select: replay any chapter a save has reached, without changing the save
- **Survival Mode (beta)** and iPad HD textures, if you also own the iPad version: put its `.ipa` next to the
  executable with your APK ([how to add it](docs/INSTALL.md#adding-your-game-files))
- Checkpoint save system, and works with original saved games
- Runs smoothly on low-end desktops
- Windows (x86-64), Linux (x86-64 / ARM64), and macOS (Apple Silicon, macOS 15+) support
- Optional Native renderer (on by default on macOS): dynamic lights, shadows, ambient occlusion, bloom, anti-aliasing
- Texture pack support in both Legacy and Native renderers (PNG and Reanimated HD KTX1 — see [docs/TEXTURE_PACKS.md](docs/TEXTURE_PACKS.md))
- Higher frame rates, skippable cutscenes, Quit button, extended Options menu
- In-game dev options (god mode, spawn enemies, level select, ...)
- Many bug fixes and enhancements over the original

## Install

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

**Windows:** download `deadspace-TAG-windows-x86_64-portable.zip` from [Releases](../../releases), extract
it into a writable folder, and either put your APK (and an optional iPad IPA) next to `deadspace.exe` or run:

```powershell
.\deadspace.exe --apk "D:\Games\game.apk"   # first run only
.\deadspace.exe
```

**Linux (x86-64 / ARM64):** download `deadspace-TAG-linux-x86_64-portable.zip` or
`deadspace-TAG-linux-aarch64-portable.zip` from [Releases](../../releases), extract it, install the host
libraries (`sudo apt install libsdl2-2.0-0 libgl1 zlib1g libstdc++6` on Debian/Ubuntu) and run:

```sh
chmod +x deadspace
./deadspace --apk "$HOME/Games/game.apk"   # first run only
./deadspace
```

**macOS (Apple Silicon):** download `deadspace-TAG-macos-arm64-portable.zip` from [Releases](../../releases),
extract it into a writable folder, clear Gatekeeper quarantine (ad-hoc signed build), and run:

```sh
xattr -dr com.apple.quarantine .
chmod +x deadspace
./deadspace --apk "$HOME/Games/game.apk"   # first run only
./deadspace
```

macOS builds run on Apple Silicon (M1–M4, macOS 15+) with SDL2 bundled in `lib/` (no Homebrew required). They use
an OpenGL 4.1 Core Profile with the Native renderer on by default; switch to Legacy with `F8` or in Options > Graphics. See [docs/MACOS_PLAYTEST.md](docs/MACOS_PLAYTEST.md) for macOS notes.

The Windows binaries are not code-signed, so Windows or your antivirus may warn about an unknown
publisher or report a false positive.

**APK support:** original-layout ARM32 APKs (A–D) and Reanimated nested ARM32 APKs (including optional
HD KTX1 texture packs, controlled by Options > Graphics > Texture Packs) are supported; ARM64-only APKs
without an ARM32 game core are refused. See [APK support](docs/APK_IMPORT.md).

More detail (updating, uninstalling, portable mode, isolated APK testing, Linux notes):
[docs/INSTALL.md](docs/INSTALL.md).

## System requirements (theoretical minimum)

| Component | Legacy mode (minimum) | Native renderer (optional) |
| --- | --- | --- |
| **OS** | Windows 10/11 (64-bit), Linux x86-64 / ARM64 (Debian 12 / `glibc 2.36+`; 4/16/64 KiB ARM64 pages), or macOS 15+ (Apple Silicon) | Same (on by default on macOS) |
| **CPU** | Dual-core 64-bit x86-64 (~2.0 GHz+; SSE4.1/4.2 helpful for JIT) or ARM64 (ARMv8-A) | Same (quad-core recommended for high frame rates / HD texture decoding) |
| **RAM** | 2 GB minimum (4 GB recommended; ~300–500 MB committed in practice, 4 GiB virtual address space reserved) | 4 GB recommended (more with HD texture packs) |
| **GPU** | OpenGL 2.1 Compatibility Profile with FBO support (e.g. Intel HD 2000/3000, GeForce 8-series, Radeon HD 2000+, or software Mesa `llvmpipe` at lower resolution); on macOS, OpenGL 4.1 Core Profile | OpenGL 3.0+ Compatibility Profile (OpenGL 3.3–4.6 unlocks all Native effects); on macOS, OpenGL 4.1 Core Profile |
| **Storage** | ~400 MB for imported stock assets (~750 MB with Reanimated HD pack; about 850 MB more with an iPad IPA), plus temporary space during import | Same |
| **Controller** | Optional (any SDL-supported gamepad) | Optional |

## Player guide

Read the [online player guide](https://dafioram.github.io/dead-space-mobile-pc/) for controls,
saving, upgrades, weapons and enemies. The guide is a work in progress.
Hosting and editing instructions: [docs/PLAYER_GUIDE.md](docs/PLAYER_GUIDE.md).

## Saves

Saves and settings live in `userdata/` beside the executable. Close the game and back up the whole
folder before updating or trying developer commands. `--no-save` plays on a temporary copy and discards
progress on exit. Details: [save/load reliability](docs/SAVE_LOAD_RELIABILITY.md).

## Controls

Mouse and keyboard, or any controller SDL recognises (Xbox, PlayStation with PS4/PS5 health-reactive light
bar, and PS3 prompts). Bindings and optional **Combine Kinesis/Interact** (separate by default) are
configurable in Options > Controls / Controller.

See the [online player guide](https://dafioram.github.io/dead-space-mobile-pc/#controls) for full
keyboard, mouse and controller bindings, or [docs/CONTROLS.md](docs/CONTROLS.md) for
`port_settings.ini` options and input internals.

## Common options

`--apk FILE`, `--game-dir DIR`, `--windowed`, `--width W --height H`, `--fps N`, `--msaa N`,
`--data DIR`, `--no-save`, `--unlock-hard`, `--log FILE`, `--verbose`. See
[docs/cli_options.md](docs/cli_options.md) or run `deadspace --help` for the full list.

## Troubleshooting

- **Slow frame rate:** try Legacy in Options > Graphics (or press F8), turn anti-aliasing off (`--msaa 0`),
  lower render resolution (e.g. `--width 960 --height 540`), and update your GPU driver.
- **Import refused:** read the log and confirm the APK layout is supported.
- **Crash or bug:** open an [issue](../../issues) and include your `deadspace.log` (and `crash.dmp` on
  Windows). If you have started the game again since, send `deadspace.previous.log` too, which is the log of the run before. Logs can contain personal paths; never attach APKs, game assets, saves or dumps to a public issue.

## Status

Play-tested start to finish on a low-end Windows PC and an Apple Silicon Mac (Legacy renderer) with no
major issues, and no known way to crash it through normal play. Linux has had much less testing. There
are a few minor graphical and audio glitches that are infrequent and don't affect gameplay. New Game+
works but is not extensively tested. Linux tested with X11 on Linux Mint 22.3, Wayland on Ubuntu 26.04,
and ARM64 Debian (including software Mesa `llvmpipe` on Android).

## More documentation

- [Installation, saves and uninstalling](docs/INSTALL.md)
- [macOS Apple Silicon guide](docs/MACOS_PLAYTEST.md)
- [Controls configuration and input internals](docs/CONTROLS.md)
- [Rendering: renderers, performance and Native effects](docs/RENDERING.md), [Native preparation](docs/NATIVE_PREPARATION.md)
- [Texture packs and modding guide (PNG & HD KTX1)](docs/TEXTURE_PACKS.md)
- [Command-line options](docs/cli_options.md)
- [Playing a map of your own](docs/CUSTOM_MAPS.md)
- [Survival compared with the iPad version](docs/SURVIVAL.md)
- [Debug views, console and developer interface](docs/debug_menu.md)
- [APK import and isolated tests](docs/APK_IMPORT.md), [APK inventory](docs/ANDROID_ASSET_SUPPORT.md)
- [Save/load reliability](docs/SAVE_LOAD_RELIABILITY.md), [save file format](docs/SAVE_FORMAT.md)
- [Audio and subtitles](docs/AUDIO_SUBTITLES.md)
- [Difficulty, damage, armor and health regeneration](docs/DIFFICULTY_AND_HEALTH.md), [normal and Uber enemies](docs/ENEMY_VARIANTS.md)
- [Building from source](docs/BUILD.md), [development rules, tests, CI and source layout](docs/DEVELOPMENT.md), [Releasing](docs/RELEASING.md)
- Engine & hook design notes: [solver row initialization](docs/SOLVER_ROW_INITIALIZATION.md),
  [scripted input ownership](docs/SCRIPTED_INPUT_OWNERSHIP.md), [store list lifetime](docs/STORE_LIST_LIFETIME.md),
  [scene cache lifetime](docs/SCENE_CACHE_LIFETIME.md), [zero-G areas](docs/ZERO_G_ROOMS.md),
  [camera](docs/ZERO_G_CAMERA.md) and [steps and slopes](docs/STEPS_AND_SLOPES.md)

Pull requests are welcome. Read the [development and private-data rules](docs/DEVELOPMENT.md) first. Never attach APKs, assets, saves or dumps.

## Credits

See [CREDITS.md](CREDITS.md) for contributors and acknowledgments.

## Legal

This is a fan project for people who own the game. The repository and release packages contain none of the
game's code, data or assets; they are read from the user's own APK on the user's machine. Dead Space is a
trademark of Electronic Arts Inc. The port's own source is in this repository; `external/dynarmic` is
under its own licence.
