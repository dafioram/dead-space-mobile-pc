# macOS Apple Silicon Guide

> **OpenGL 4.1 Core Profile (Native renderer default).**
> This build runs natively on Apple Silicon Macs with the Native renderer enabled by default, plus a live
> Legacy pass-through toggle (`F8` or **Options > Graphics**).
> Feedback and `deadspace.log` reports are welcome on GitHub Issues.

## Requirements

- **Apple Silicon Mac** (M1 / M2 / M3 / M4, native `arm64`) running **macOS 15 (Sequoia) or newer**.
- **Intel (x86-64) Macs are not supported**, and running under Rosetta 2 is not supported.
- **Your own Android Dead Space (2011 mobile) APK** (original, legacy, or Reanimated ARM32 APK). No game data is included.
- **Homebrew is not required** to run the packaged build — SDL2 is bundled inside `lib/` next to `deadspace`.

## First-run setup (Gatekeeper & APK import)

Because this build is ad-hoc signed rather than Apple Developer notarized, macOS Gatekeeper will
block it until you clear the download quarantine attribute.

1. Unzip the portable archive into a writable folder (for example `~/Games/deadspace`).
2. Open **Terminal** in that folder and clear Gatekeeper quarantine + ensure execute permission:
   ```sh
   xattr -dr com.apple.quarantine .
   chmod +x deadspace
   ```
3. Import your own APK on first run (either drop the `.apk` file in the same folder as `deadspace`, or pass it explicitly):
   ```sh
   ./deadspace --apk /path/to/DeadSpace.apk
   ```
4. On later launches, start directly from that folder:
   ```sh
   ./deadspace
   ```
   Optional flags: `./deadspace --windowed`, `./deadspace --width 1280 --height 720`, `./deadspace --msaa 0`, `./deadspace --no-save`. See [cli_options.md](cli_options.md) or run `./deadspace --help` for the full list.

## Current macOS notes & limitations

- **Native renderer (OpenGL 4.1 Core Profile):** Runs with the **Native** renderer by default (bloom,
  ambient occlusion, sharpening, dynamic lights, shadows, anisotropic filtering, MSAA, and HD texture packs).
  Because macOS caps OpenGL at 4.1 (without `GL_ARB_clip_control`), standard-Z depth is used automatically
  instead of reversed-Z. Press `F8` or change **Renderer** in **Options > Graphics** to switch live between
  **Native** and shader-backed **Legacy** pass-through mode.
- **Logging:** `deadspace.log` (written beside `deadspace`) records startup, display, input, audio, and
  save/load information. Pass `--verbose` (or `-v`) if you need full debug diagnostics for a bug report.
- **Saves and settings** live in `userdata/` beside `deadspace`. Use `--no-save` if you want a disposable
  test session that leaves `userdata/` untouched.

## What to test

If you are helping playtest this build, the most valuable checks are:

1. **Launch & APK import:** Does `./deadspace` start cleanly on a Mac without Homebrew? Does APK import complete without error?
2. **Display & Retina scaling:** Does the window size, mouse click position in menus, `--windowed` / `F11` fullscreen toggling, and `Cmd+Tab` focus switching behave properly on a Retina display?
3. **Mouse & keyboard:** Does mouse look capture smoothly in gameplay, release cleanly in menus / on `Esc` / while holding `Left Alt`, and match the [online player guide](https://dafioram.github.io/dead-space-mobile-pc/#controls)?
4. **Controllers:** Do Xbox / DualSense / DualShock 4 controllers work over USB and Bluetooth (including PlayStation labels and light bar)?
5. **Audio:** Do music, sound effects, and dialogue play cleanly without crackling or dropouts?
6. **Saves & reloads:** Do automatic checkpoints, manual save stations, quitting, and reloading work across restarts?
7. **Performance, Native effects & MSAA:** Does 60 FPS hold at default resolution with Native effects (AO, bloom, dynamic lights, shadows)? Does live `F8` / **Options > Graphics** toggling between Native and Legacy and changing MSAA work cleanly with zero `glGetError()` warnings in `deadspace.log`?

## Reporting results

Open a [GitHub issue](https://github.com/dafioram/dead-space-mobile-pc/issues) with:

- Your **macOS version** and **Apple Silicon chip** (e.g., macOS 15.2, M2)
- What worked and what broke (menu, gameplay, input, audio, crash, etc.)
- Your `deadspace.log` file (and the macOS Crash Report from Console.app if it crashed)

> **Privacy & asset rules:** Review `deadspace.log` before uploading — it may contain local directory paths.
> **Never** attach APKs, extracted game assets (`gamedata/`), or save files (`userdata/`) to public issues.
