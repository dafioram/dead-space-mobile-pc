# Development and private game data

For command-line flags and disposable `--no-save` sessions, see
[cli_options.md](cli_options.md); for console commands, debug keys and the `--dev`
interface, see [debug_menu.md](debug_menu.md) (included as `docs/debug_menu.md` in
portable packages). No-save sessions protect the userdata source, but cannot
protect it from a helper that deletes it before launch, such as
`tools/dev.py start --fresh`.

## Never commit or distribute game data

Supply your own legally obtained APK. Keep APKs, OBBs, extracted assets and ARM
libraries outside this checkout when possible. Imported `gamedata/`, `assets/`,
saves and dumped textures are ignored as a second line of defence. Do not use
`git add -f` to bypass these rules. Do not upload private data as CI artifacts,
test fixtures, release attachments or diagnostic bundles.

Before every commit, check the **indexed** files:

```sh
python tools/check_assets.py --staged
```

Audit the whole index (including files that were force-added or already committed):

```sh
python tools/check_assets.py --tracked
python -m unittest discover -s tests -p "test_asset_policy.py" -v
```

Before publishing, copy only explicitly selected port binaries and documentation
to a clean staging directory, then check it:

```sh
python tools/check_assets.py --package release/staging
```

The checker rejects known private paths/extensions, Android DEX and ARM32 ELF
content, and private files inside ZIP archives, including nested archives. It is
a safety net, not a copyright classifier: renamed textures and arbitrary opaque
archives cannot all be identified automatically. Never package a whole working
tree or build directory. Submodule contents are not scanned by the index check;
third-party dependencies must remain pinned and reviewed separately.

Tests must generate tiny synthetic data in temporary directories. Never copy
fixtures from the APK, even when testing a reported game-data bug. Gameplay
checks requiring real assets or saves stay local and are reported separately
from public, asset-free tests.

## Building from source

See [BUILD.md](BUILD.md) for platform build instructions (Windows MSYS2, Linux x86-64/ARM64, macOS Apple Silicon), submodule setup, portable staging, and the lightweight test-only build.

## Asset-free tests

See [BUILD.md](BUILD.md#asset-free-test-only-build) for configuring and running the test-only build (no SDL2, OpenGL, Dynarmic, submodules, or APK required). The normal application build includes these tests by default (`-DBUILD_TESTING=ON`). Tests keep checks enabled in release builds and generate all APK/ELF-like inputs in temporary directories. The generated ELF header is deliberately non-executable and contains no game code.

Coverage includes the production APK importer (supported layouts and ZIP
compression, texture-mode markers, missing/invalid/truncated inputs), settings
parsing/persistence, and the same file-opening helper used by JNI AssetManager.
Directory rejection is the regression check for upstream issue #5/PR #9. Python
tests also check the asset policy and gameplay smoke-test exit status.

Native tests also cover interaction-zone distance checks, including large objects
with distant origins, exact search boundaries, three-dimensional distance and
invalid bounds, plus floor/slope/wall/ceiling interaction frames and debug-volume
round trips. Their geometry is synthetic and is not copied from game assets.

Marker-based interaction zones retain their full world orientation while keeping
dimensions in metres (model scale is removed). Geometry checks cover rotated
corners and distances, reflected/invalid marker axes, strict box overlap, empty
corners of enclosing AABBs, and skew edge-edge separation. Selection and the debug
overlay use the same oriented boxes; separate markers are not joined by a union.

`scene_cache` compiles the production light/cache handlers with declaration-only
SDL/GL headers, synthetic memory and native-call stand-ins. It checks world/node
retirement and address reuse, construction readiness, live type/ownership gates,
normal fade timing, fixture/fog invalidation, temporary-reference balance, cyclic
parents, lock release around native transforms/releases, and read-only teardown
diagnostics. It executes no game instructions and requires no SDL/GL packages.

`save_io`, `save_adapters` and `save_processes` cover checked atomic profile I/O,
bounded SBIN inspection, actual descriptor/stdio handlers, native save/load return
policy with simulated registers, and helper-process lock/termination boundaries.
Fixtures/fuzz mutations are synthetic; no retail code, assets or saves are
executed or distributed. See `SAVE_LOAD_RELIABILITY.md` for guarantees and limits.
Helpers deliberately terminate only themselves, never a game process.

This is a baseline regression suite, not a claim that the importer handles every
malformed archive safely. CRC verification and comprehensive importer hardening
remain separate work. Tests do not launch the JIT, render, or validate gameplay.

## Ordinary host/input log context

Normal startup logging (no extra diagnostic flag) records the SDL-selected video
backend, compiled/runtime SDL versions and requested `SDL_VIDEODRIVER` override.
Linux additionally records kernel release/architecture, bounded desktop/session
environment hints and whether WSL environment markers are present. It does not
dump the environment, hostname, WSL distro name or display socket paths.

The selected SDL backend is the application's backend, not proof of the whole
desktop setup: `x11` can be XWayland, `wayland` can be nested Weston, and session/
WSL environment markers are hints only. Startup display/refresh, drawable size
and swap interval are SDL-reported configuration, not measured display cadence.

Mouse-mode transitions log the existing request's result/error and SDL-reported
relative state. A successful request does not establish host pointer confinement.
Logging does not change gameplay ownership, cursor policy, backend selection,
capture retries, graphics or frame pacing; failed requests keep existing behavior.
The asset-free `host_diagnostics` test compiles the production logger with
declaration-only SDL adapters, not a graphical session or live input backend.

## Continuous integration

`.github/workflows/build.yml` checks pushes and pull requests, and supports manual
runs. A private-data policy gate runs before recursive submodule checkout and
builds. Debian 12 containers (`linux-x86_64` and `linux-aarch64`) and Windows
Server 2022 (MSYS2 MINGW64) build the complete application and run CTest without
any APK, game assets, graphical session or credentials for private data.

Successful builds upload `deadspace-<platform>-<commit>` development artifacts,
retained for 14 days. `tools/stage_build.py` creates a **new** staging directory
from an explicit allowlist, includes dependency notices, generates build
information and SHA-256 checksums, and checks the package before uploading.
It never copies tests, saves, logs,
game data or an entire build directory. Linux artifacts require the host
libraries listed in the [Linux install notes](INSTALL.md#installing-linux); they are not universal AppImages.

Actions are pinned to commit IDs, job tokens have read-only contents permission,
checkout credentials are not persisted, and no `pull_request_target` workflow
executes untrusted code. The ordinary build workflow publishes no releases and
builds no installer. A separate published-release/manual-backfill workflow builds
exact-tag portable assets, verifies them, and uploads them with a narrowly scoped
write-permission job. The Windows installer stays manual; see [RELEASING.md](RELEASING.md).

## Source layout

- `src/cpu.*`: dynarmic wrapper, guest threads, host<->guest calls (SVC stubs)
- `src/memory.*`: 4 GiB guest address space, heap, mmap regions
- `src/elf_loader.*`: loads/relocates the ARM shared library, symbolizes addresses
- `src/hle/`: bionic libc, stdio, printf/scanf, pthreads, liblog, GLES 1.1 -> OpenGL, timing
- `src/jni/`: JNIEnv/JavaVM tables and host versions of the Java classes the game calls
- `src/apk.*`: APK and optional iOS IPA (zip) import
- `installer/`: the Windows installer / uninstaller
- `src/render/native.*`, `src/lights.*`: the native renderer: lighting, shadow maps, post-processing
- `src/texpack.*`, `src/ktx_texture.h`, `src/ipad_textures.h`: texture packs (PNG overrides, HD KTX, iPad 2 HD diffuse/specular maps)
- `src/native_audio.*`, `src/audio_mixer.h`, `src/sps_decode.h`, `src/game_codecs.*`, `src/sps_scan.h`: the native audio player, its `.sps` decoder,
  its use of the game's own decoders and the check for edited games (see [AUDIO_SUBTITLES.md](AUDIO_SUBTITLES.md))
- `src/dev_menu.*`: shows the original game's own developer menu and model viewer (see [debug_menu.md](debug_menu.md#the-games-own-developer-menu))
- `src/custom_map.*`: `--map`, playing a map file that is not in the game (see [CUSTOM_MAPS.md](CUSTOM_MAPS.md))
- `src/survival_mode.*`: Survival mode arenas, wave progression, and banking Credits and Power Nodes for Story (see
  [SURVIVAL.md](SURVIVAL.md))
- `src/survival_hud.*`, `src/survival_hud_policy.h`: Survival's display, as on the iPad: clock, combo, Credits and the
  numbers that float up from an enemy. The Android game has the iPad's layout (`HUD_RIG_SURVIVAL`) but no code for it
- `src/survival_sounds.*`: the iPad's sounds for Survival, from the imported files
- `src/high_fps_physics.h`: Bullet steps that match each frame's time, and the zero-G landing guard
- `src/zero_g_jump.*`: keeps the player in place while a zero-G jump begins
- `src/floor_step.*`: walking over low steps and onto slopes at any frame rate (see [STEPS_AND_SLOPES.md](STEPS_AND_SLOPES.md))
- `src/weapon_cooldowns.*`: a cooldown of its own for each gun, for any slot of the player's weapon index
- `src/fire_mode_switch.*`: lets Alt Fire turn the Ripper back while it is still switching, as the other guns do, and keeps the
  Ripper and the Line Gun from firing during the switch
- `src/ripper_blade.*`: keeps the Ripper's held blade above the floor while a body presses on it
- `src/input.*`, `src/menu_nav.*`: keyboard, mouse and controller; menu navigation
- `src/native_options.*`, `src/options_screen.*`, `src/options_model.h`, `src/ui_painter.*`: the Options screen: the
  settings behind its rows, drawing, its rules (without any drawing or game code), and shapes and text in both renderers
- `src/sbin.*`, `src/sound_base_patch.*`, `src/game_patches.*`: patches the game's menu data (SBIN databases:
  keyboard / controller wording, the main menu's Quit button) and repairs broken dialogue chains
  in `published/sounds/soundBase.sb` (see [AUDIO_SUBTITLES.md](AUDIO_SUBTITLES.md))
- `src/settings.*`: port settings (`userdata/port_settings.ini`)
- `tools/`: dex disassembler, ARM disassembly helpers, texture/screenshot utilities
  (`tools/disas.py [--lib LIB.so] [-s] SYMBOL` disassembles a function of the game library, `-s` names the
  targets of its calls, and `--grep REGEX` lists symbols; use it to check object layouts before the port relies
  on them. It reads the ELF file itself and needs only `pip install capstone`; binutils' `c++filt` is optional and
  only makes `-s` output readable)
- `tools/sbin.py`: reads the game's SBIN databases (layouts and the save files): `dump`, `diff`, `verify`, `census`
  and `set`, which changes, adds and removes values, for example to
  [make a save for a test](SAVE_FORMAT.md#making-a-save-for-a-test); the format is in [SAVE_FORMAT.md](SAVE_FORMAT.md). `tests/test_sbin.py` builds its own
  databases, so no save or asset is needed
- `tools/save.py [FOLDER] [--all | --check]`: read-only summary of a `userdata` folder, built on `sbin.py`: missing
  achievements with their progress, and each slot's chapter, difficulty and play time. `--check` looks for values the game
  cannot produce (exit code 1) or only with debug options or edits; run it after `sbin.py set`
- `tools/audio_subtitles.py`: inspects and audits `soundBase.sb`, `subtitles.sb`, and `.sps`/`.sph` audio, exports
  EA XAS1 `.sps` clips or full chains to `.wav`/`.mp3`, and exports subtitles to `.srt`/`.txt` (see
  [AUDIO_SUBTITLES.md](AUDIO_SUBTITLES.md))
