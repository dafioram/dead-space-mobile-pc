// Clean-room host audio backend replacing im::SoundManager + EAAudioCore with
// pure-C++ EA-XAS1 decoding (sps_decode.h) and multi-voice SDL2 mixing (audio_mixer.h).
#pragma once

namespace native_audio {

void set_requested(bool on);
bool requested();
bool active();

// Optional raw 44.1 kHz stereo S16 PCM capture path (mirrors --dump-audio).
void set_dump_path(const char* path);

// Installs im::SoundManager entry hooks. Must be called before SoundManager runs.
bool install();

// Queries and plays clips directly from indexed iOS/iPad FSB4 banks (published/sounds/*.fsb).
// `ref` accepts explicit bank refs ("fsb://weapons.fsb#fire_loop", "weapons.fsb#2") or bare stems.
bool has_fsb_clip(const char* ref);
int play_fsb_clip(const char* ref, bool loop = false, int mode = 0, float x = 0.0f, float y = 0.0f, float z = 0.0f,
                  float min_range = 5.0f, float max_range = 30.0f);
void stop_handle(int handle);

// Stops mixing and closes the host SDL2 audio device cleanly.
void shutdown();

}  // namespace native_audio
