# Audio and subtitles

Everything about sound in the port: the two audio players, the sound formats each can read, edited games, settings, log
lines, and how the game stores and plays dialogue and subtitles.

- [The two players](#the-two-players)
- [Sound formats](#sound-formats) and [edited games](#edited-games)
- [Settings and options](#settings-and-options)
- [What is played, and how loud](#what-is-played-and-how-loud)
- [Finding an audio problem](#finding-an-audio-problem)
- [Files](#files), [playback and chaining](#runtime-playback--chaining-libdeadspaceso)
- [Repairs](#repaired-in-memory-category-a) and [known remaining items](#known-remaining-items-deferred-for-later-categories-bd--runtime-notes)
- [Export tool](#inspection--export-tool-toolsaudio_subtitlespy)

## The two players

| | Native player (default) | Original player |
|---|---|---|
| What it is | The port's own mixer on SDL2, in place of `im::SoundManager` | The game's `EAAudioCore`, run as ARM code |
| Sound effects at once | 48 | 6 (4 in the unpatched game, see `src/audio_voices.cpp`) |
| Dialogue and music | One slot each | One slot each |
| Sample rate | The device's own | 44,100 Hz |
| Code | `src/native_audio.cpp`, `src/audio_mixer.h`, `src/sps_decode.h`, `src/game_codecs.cpp`, `src/fsb_library.h` | `src/jni/java_classes.cpp` (output only) |

The player is chosen before the game starts and cannot change while it runs. The original one is used if:

- the game is started with `--legacy-audio`;
- the game has sounds whose decoder the native player cannot find ([edited games](#edited-games)); or
- a function the native player replaces is missing from the game code.

## Sound formats

Every `.sps` file names its codec in byte 4. All 686 files in the known Android editions use EA-XAS1. The others only turn
up in edited games. Both players can play the same ones:

| Codec byte | Format | Native player uses |
|---|---|---|
| `0x12` | 16-bit PCM, big-endian | Its own decoder (`src/sps_decode.h`) |
| `0x14` | EA-XAS1 (the game's own) | Its own decoder (`src/sps_decode.h`) |
| `0x15`, `0x16`, `0x17` | EALayer3 v1, v2 PCM, v2 spike (based on MP3) | The game's decoder (`src/game_codecs.cpp`) |
| `0x19` | EA Speex | The game's decoder (`src/game_codecs.cpp`) |
| `0x13` | EA-XMA | Nothing: it is in the game's codec table, but neither player has a decoder |

The native player also reads uncompressed 16-bit PCM from FSB4 banks (`src/fsb_library.h`), as in the iPad version.

### Sounds only the iPad has

The six sounds of the Heavy Pulse Rifle are missing from `soundBase.sb`. When an iPad IPA has been imported, the native player
adds them under the names the iPad uses, `deadspace/burst_rifle/fire_loop`, `shot_end`, `charged`, `warning`, `overheat` and
`active_reload_success`. `src/ipad_sounds.h` lists their clips in the iPad's banks, with the volumes and the second layer
(falling shells) of `fire_loop` and `shot_end` from its `deadspace.fev`. The [sounds of Survival](SURVIVAL.md#sounds) come from the
iPad's banks too. Nothing else does.

With `--legacy-audio` these sounds are silent: the original player cannot read the banks. The log says so at the start.

### The game's decoders

`EAAudioCore` has the decoders in the game code even when the native player is in use. `src/game_codecs.cpp` runs one over a
whole file and keeps the result, as for any other clip, in the way the original player does:

1. `DecoderRegistry::DecoderFactory` makes a decoder from the codec's `sDecoderDesc`. The only part of `Audio::Core::System` it
   needs is the allocator, so it is lent a blank one with ours.
2. Each `0x44` chunk is queued as `SndPlayer1::SubmitChunk` does, and `DecoderBaseModule::DecodeImpl` is called for 256
   samples at a time.

It takes about 2 to 3 ms for each second of EALayer3 sound. A damaged file could make a decoder read bad memory, so it runs under
`cpu::try_call`, which gives up on that file instead of ending the game. The original player has no such protection.

How it was checked:

- The game's EA-XAS1 decoder, run the same way, gives the same samples as ours for 664 stock sound effects and voices.
- There are no EALayer3 or Speex files of this game to test with. Stock voices were encoded to MP3 and Speex with ffmpeg and
  repacked. All three EALayer3 variants, mono and stereo, match ffmpeg's decoding to 31 dB or better. Speex has the right
  loudness and timing but differs more from ffmpeg's.
- A conversation in all of these formats plays with both players.

The developer command `codecs DIR` repeats the comparison for the `.sps` files in a folder (see [debug_menu.md](debug_menu.md)).

### Edited games

Edited copies of the game can have voices in another format. In v1.4 those lines were silent: the native player only
read EA-XAS1, and nothing but the log said so. Now, before the game starts (`src/sps_scan.h`):

1. The names and sizes of the `.sps` files are compared with those of the known editions. If they match, which takes
   about 25 ms, nothing else is done.
2. Otherwise each file's header is read, up to the first codec that needs a decoder of the game's. The log names the file and codec.
3. If the game code has no such decoder, the original player is used for the whole session. No known edition needs this.

## Settings and options

| Where | Name | Effect |
|---|---|---|
| Options > General | Sound FX, Music | Volumes, stored in `settings.sb` as `sfx_volume` and `music_volume`. |
| Options > General | Voices (`voice_volume`, 0 to 100) | Volume of dialogue, audio logs and suit announcements (`type == 2`). In `port_settings.ini`, because `settings.sb` has no place for it. Until Options is first opened they follow Sound FX, as in the original; from then on they are separate. |
| Options > General | Headphone 3D (`headphone_3d`) | Gives sound effects a direction for headphones, see [below](#headphone-3d). Off by default. Native player only. |
| Options > Controls | Melee/Stomp Sound (`melee_sound`) | The extra swipe sound for a melee or Stomp. Off by default; the attack itself is always heard. |
| `port_settings.ini` | `audio_buffer_frames` | Native player's buffer, 256 to 4096 frames, rounded up to a power of two. `0` or absent lets the device choose. Raise it if the sound crackles; the delay grows with it. |
| Command line | `--legacy-audio` | Use the original player. |
| Command line | `--native-audio` | The default; has no effect. |
| Command line | `--dump-audio FILE` | Write what is played to `FILE` as raw 16-bit stereo at 44,100 Hz. Works with both players. |

## Headphone 3D

With stereo panning a monster behind sounds exactly like one ahead. With this option each sound effect that has a position
is changed the way a head and ears change it (`src/headphone_3d.h`):

- **From the side** it reaches the far ear up to 0.66 ms later, 4 dB quieter and with weaker high tones.
- **From behind** high tones are weaker in both ears, by up to 14 dB. This starts at about 500 Hz, lower than for real ears, because
  the monsters' growls have most of their sound below 1 kHz.
- **From straight ahead** nothing changes. Up and down are not told apart.

Directions are those seen from the camera, and loudness over distance stays as it was. Dialogue, music, sounds without a
position and Vandal's own (grunts, stomps, the weapon in hand) are not touched. It is meant for headphones: on speakers leave it off, and turn off any virtual surround
of the headset or of Windows, which would do the same thing a second time.

## What is played, and how loud

- **Output is stereo.** Sounds with a position are panned left and right and fade with distance. On 5.1 and 7.1 devices SDL sends
  the two channels to the front speakers and leaves the rest silent.
- **Dialogue** is played at the Voices volume, the same in both ears and at any distance. Sound effects are played at half
  the Sound FX volume, as in the original.
- **Voices** also covers the few cutscenes whose speech, music and effects are one recording, such as the opening
  (`deadspace/cinematics/01`). Vandal's grunts and breathing are sound effects.
- **With the original player,** Sound FX at zero also silences dialogue: the game then plays nothing at all but music.
- **Both players keep the same balance** between dialogue and background. The native one is louder overall: about
  2.5 times in recordings of the same scene.
- **Pausing** holds dialogue and continues it from the same place. Sound effects stop.
- **Skipping a cutscene** also ends its soundtrack, dialogue included.
- **Low-health warning:** the suit's voice cue is not played while a save or New Game+ is loading
  (`src/game_patches.cpp`). See [DIFFICULTY_AND_HEALTH.md](DIFFICULTY_AND_HEALTH.md) for when it is.

## Finding an audio problem

Subtitles run on their own timers, so they still appear when a voice is missing.

| Log line | Meaning |
|---|---|
| `native audio: replaced 20 im::SoundManager entry points` | The native player is in use |
| `native audio: SDL2 host mixer started (48000 Hz, 2 ch, ...)` | Output is open. `SDL_OpenAudioDevice failed` instead means no sound at all. |
| `native audio: NAME.sps uses codec 0x15 (...); using the game's own decoder for it` | An edited game. If it says `only the original player can play it`, that player is used. |
| `native audio: failed to decode ...` | That clip is silent. Logged only the first time for each file. `guest ... fault ...; call abandoned` before it means the file is damaged. |
| `native audio: missing clip ...` | The file is not in the imported game data |
| `native audio: summary ...` | Written on exit: how many effects, dialogue clips and tracks were played, and `missing` and `errors` counts |
| `audio: N underruns so far ...` | The original player is in use; a growing number means crackling |

If only dialogue is missing, start once with `--legacy-audio`. If that brings it back, the fault is in the native player;
look for `failed to decode` in the log.

## Files

### `published/sounds/soundBase.sb`
A flat sequential binary table (not SBIN) loaded by `SoundsBase::Init` via `EA::IO::FileStream` (`AssetManager.open`).
Each record is stored back-to-back until EOF:

```
u32 name_len;  char name[name_len];      // NUL-terminated key, e.g. "deadspace/vandal/dem_09"
u32 next_len;  char next[next_len];      // NUL-terminated chained key (len=1, "\0" when empty)
u32 type;                                // 0 = SFX/music pool, 2 = dedicated VO/dialogue slot
u32 mode;                                // 0 = 2D, 1 = 2D positional, 2 = 3D positional
u32 min_range;                           // converted to float (min attenuation distance)
u32 max_range;                           // converted to float (max attenuation / 3D cull distance)
u32 file_count;
  file_count * (u32 path_len, char path[path_len]); // relative to published/sounds/sfx/
```

`SoundsBase::Init` preallocates **460** (`0x1cc`) `SoundObject` slots. The shipped Android `soundBase.sb` contains
**448** records (leaving 12 free slots). Indices **429..442** are treated specially by `SoundsBase::LoadFile` and
`SoundsBase::UnloadAllSFX` as the 14 music tracks, so any appended records must go at index 448+ to preserve all
existing indices.

### `.sps` and `.sph` audio files
Audio clips under `published/sounds/` use EA's SNS/SPS block stream with EA XAS1 4-bit ADPCM (`codec = 0x14`, 22050 Hz,
mono `0x00` or stereo `0x04`):

- **`.sph` (8 bytes):** `codec(1) channels_flags(1) sample_rate_be(2) flags_and_samples_be(4)` where
  `channels = (channels_flags >> 2) + 1` and `num_samples = u32_be & 0x1FFFFFFF`.
- **`.sps`:** Big-endian 4-byte block headers (`type(1) + size_be(3)`):
  - `0x48` (12 bytes): same 8-byte header payload as `.sph`.
  - `0x44`: `u32_be block_samples` followed by interleaved 76-byte XAS1 blocks (128 PCM samples per block per channel:
    4 × 4-byte sub-block headers + 15 × 4-byte interleaved nibble rows).
  - `0x45` (4 bytes): end-of-stream block.

### `published/data/subtitles.sb` and `published/stringdata/<lang>/deadspace.bin`
Both are SBIN v2 databases:

- `subtitles.sb` stores an array of `Subtitle { AudioName, Steps[] }` where each `Step` has `{ ID, timeout }`
  (`timeout` in milliseconds, or `-1.0` for single-step clips that stay up for the sound duration).
- `stringdata/<lang>/deadspace.bin` stores `StringTable` → `StringPair { stringid, string, halversion }`, resolving
  each `Step.ID` to localized text.

## Runtime playback & chaining (`libDeadSpace.so`)

1. Triggers (`SoundEmitter::playSound` or `GameObject::playSound`) call **both** `SoundManager::playSound(key, pos)`
   and `Hud::startSubtitle(key)`. The HUD steps through `Steps[]` independently on its own millisecond timers.
2. `SoundsBase::GetSoundDataByName` looks up records by 32-bit FNV-1 hash (`SoundObject::hashCode`).
3. For **`type == 2`** records (all dialogue and almost all suit announcements):
   - `SoundManager::playSound` uses a dedicated single slot (`sm + 0x60`) separate from the 6-slot SFX pool (`sm + 0x64`),
     stops any previous voice in `sm + 0x60`, copies `SoundObject::next` into `sm + 0xa0` (`nextSoundName`), and starts playback.
   - Each frame, `SoundManager::onUpdate` polls `SoundEngine::IsPlaying(voice, 1.0f)`. Once the active `type == 2`
     voice finishes and `sm + 0x60` clears, if `nextSoundName` (`sm + 0xa0`) is non-empty, it calls `playSound(nextSoundName)`
     to play the next clip in the chain.

## Repaired in memory (Category A)

`src/sound_base_patch.cpp` (hooked via `patches::asset("published/sounds/soundBase.sb")` in `src/game_patches.cpp`)
repairs four multi-step dialogue chains where the shipped Android `soundBase.sb` omitted `next` links or orphan `.sps`
files that are already present on disk:

| Map | Trigger key | Repair applied in memory |
|---|---|---|
| `04_food_01.scene.sb` (Ch. 8) | `deadspace/vandal/dem_09` | Link `next` → existing unlinked `deadspace/vandal/dem_09a` (`sfx/vo/tyler/Dem_15.sps`) |
| `06_titan_01.scene.sb` (Ch. 11) | `deadspace/vandal/dem_06` | Append `deadspace/vandal/dem_06a` (`sfx/vo/tyler/Dem_18.sps`, `type=2`) and link `dem_06.next` |
| `06_titan_01.scene.sb` (Ch. 11) | `deadspace/vandal/dem_07` | Append `deadspace/vandal/dem_07a` (`sfx/vo/tyler/Dem_16.sps`, `type=2`) and link `dem_07.next` |
| `01_gov_01.scene.sb` (Ch. 1) | `deadspace/sabotage/start` | Link `deadspace/sabotage/start_1.next` → existing unused chain `deadspace/sabotage/hell_is_that` (`_1`..`_3`, 4 clips completing the 6-step subtitle) |

Orphan entries are only appended if the corresponding `.sps` file exists in the user's extracted assets and total
records stay within `SoundsBase`'s 460-slot capacity.

## Known remaining items deferred for later (Categories B–D & runtime notes)

### Category B — Map-referenced subtitle keys missing from `soundBase.sb`
- **`deadspace/vandal/tram_01`** (`01_gov_04.scene.sb`, step `Van_29`): Absent from `soundBase.sb`, and there is no
  `TRAM_01.sps` file. However, `deadspace/vandal/tram_07` (`sfx/vo/vandal/TRAM_07.sps`, 1.36 s) sits unused in
  `soundBase.sb` and matches the `Van_29` subtitle line — candidate for a future alias/entry if verified in-game.
- **`deadspace/prologue/intro`** (`01_gov_01.scene.sb`, 7 steps): Absent from `soundBase.sb` with no matching individual
  `.sps` files on disk; appears superseded by the mixed prologue track `deadspace/cinematics/01`.

### Category C — Wrong channel type on a mapped voice line
- **`deadspace/suit/locations/enter_reactor`** (`06_titan_reactor_01.scene.sb`, `suit_09_Now_entering_reactor_01_02.sps`):
  Tagged `type = 0` (regular SFX pool) instead of `type = 2` (VO slot) — the only mapped voice line with `type = 0`.
  The original player may drop it when its 6 effect slots are full; the native one has room.

### Category D — Unused / unmapped `subtitles.sb` entries
- `deadspace/tyler/5-1_06`: 8-step subtitle track, missing from `soundBase.sb`, not referenced by any map.
- `deadspace/vandal/1-1_15`: Standalone subtitle entry missing from `soundBase.sb` and unreferenced by maps (the actual
  `1-1_15.sps` clip plays via `deadspace/sabotage/daina_1`).
- `deadspace/vandal/2-1_03`: Present in `soundBase.sb` with `type = 0` and an empty `files` list, not referenced by any map.

### Runtime note — Single `type == 2` VO slot preemption
Because all dialogue and suit announcements share one `type == 2` slot (`sm + 0x60`) and one `nextSoundName` string
(`sm + 0xa0`), a suit announcement (e.g. low health, waypoint updated, quarantine) firing mid-conversation immediately
stops the active VO and overwrites `nextSoundName`, cutting off the rest of a chained conversation while subtitles keep
advancing on their timers. The native player does the same. A fix
would need a small VO queue or priority rule (`Mixer::play_vo`).

## Inspection & export tool (`tools/audio_subtitles.py`)

```
python tools/audio_subtitles.py audit ASSETS_DIR
python tools/audio_subtitles.py dump ASSETS_DIR --filter tyler
python tools/audio_subtitles.py export-audio ASSETS_DIR --key deadspace/vandal/dem_09 --chain -o dem_09.wav
python tools/audio_subtitles.py export-audio ASSETS_DIR --key deadspace/vandal/dem_09 --chain --format mp3 -o dem_09.mp3
python tools/audio_subtitles.py export-subtitles ASSETS_DIR --key deadspace/vandal/dem_09 --format srt -o dem_09.srt
python tools/audio_subtitles.py export-subtitles ASSETS_DIR --format txt -o all_subtitles.txt
```

WAV export uses pure Python (EA XAS1 decoder, no external dependencies); MP3 export invokes `ffmpeg` from `PATH`.
