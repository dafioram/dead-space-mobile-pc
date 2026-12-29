// Clean-room host audio backend replacing im::SoundManager + EAAudioCore with
// pure-C++ EA-XAS1 decoding (sps_decode.h) and multi-voice SDL2 mixing (audio_mixer.h).
#pragma once
#include <string>

#include <string>

namespace native_audio {

void set_requested(bool on);
bool requested();
bool active();

// Optional raw 44.1 kHz stereo S16 PCM capture path (mirrors --dump-audio).
void set_dump_path(const char* path);

// Installs im::SoundManager entry hooks. Must be called before SoundManager runs.
bool install();

// The Voices option: dialogue, audio logs and suit announcements (soundBase type 2), in percent. Works with both players.
// Until it is first set they follow the Sound FX volume, as in the original.
int voice_volume();
void set_voice_volume(int percent);
// Headphone 3D: the direction of sound effects for headphones instead of stereo panning. Off by default. Only this
// player has it, not --legacy-audio.
bool headphone_3d();
void set_headphone_3d(bool on);

void install_voice_volume();  // for the original player; call when install() was not used or failed

// Plays a sound by its name in soundBase.sb, not placed in the level. -1 if it cannot be played.
int play_event(const std::string& name);

// Queries and plays clips directly from indexed iOS/iPad FSB4 banks (published/sounds/*.fsb).
// `ref` accepts explicit bank refs ("fsb://weapons.fsb#fire_loop", "weapons.fsb#2") or bare stems.
bool has_fsb_clip(const char* ref);
int play_fsb_clip(const char* ref, bool loop = false, int mode = 0, float x = 0.0f, float y = 0.0f, float z = 0.0f,
                  float min_range = 5.0f, float max_range = 30.0f);
void stop_handle(int handle);
// Plays a clip of the iPad's banks, such as "ui.fsb#timer1", at a part of the Sound FX volume. Returns the handle, or -1 if
// there is no such clip or this player is not used.
int play_ipad_clip(const std::string& ref, bool loop, float volume);

// Stops mixing and closes the host SDL2 audio device cleanly.
void shutdown();

}  // namespace native_audio
