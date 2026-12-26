#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "audio_mixer.h"
#include "fsb_library.h"

namespace {

std::shared_ptr<audio_mixer::Clip> make_dc_clip(std::uint32_t frames, float val, std::uint32_t rate = 22050,
                                                std::uint16_t ch = 1, bool loop = false,
                                                std::uint32_t loop_start = 0) {
    auto c = std::make_shared<audio_mixer::Clip>();
    c->sample_rate = rate;
    c->channels = ch;
    c->frame_count = frames;
    c->loop = loop;
    c->loop_start = loop_start;
    c->samples.assign(std::size_t(frames) * ch, val);
    return c;
}

void test_spatial_math() {
    using namespace audio_mixer;
    const Vec3 lpos{0.0f, 0.0f, 0.0f};
    const Vec3 lfwd{0.0f, 0.0f, 1.0f};

    // Mode 0: centered, never culled
    auto g0 = compute_spatial_gains(0, lpos, lfwd, {100.0f, 0.0f, 0.0f}, 0.5f, 5.0f, 30.0f, true);
    assert(!g0.culled && std::fabs(g0.left - 0.5f) < 1e-5f && std::fabs(g0.right - 0.5f) < 1e-5f);

    // Mode 2: culled beyond max_range
    auto gc = compute_spatial_gains(2, lpos, lfwd, {0.0f, 0.0f, 31.0f}, 0.5f, 5.0f, 30.0f, true);
    assert(gc.culled);

    // Mode 2: directly in front at distance 10 (min=5 -> inverse-square = 25/100 = 0.25)
    auto gf = compute_spatial_gains(2, lpos, lfwd, {0.0f, 0.0f, 10.0f}, 1.0f, 5.0f, 30.0f, true);
    assert(!gf.culled && std::fabs(gf.left - 0.25f) < 1e-4f && std::fabs(gf.right - 0.25f) < 1e-4f);

    // Mode 1: directly to the side pans cleanly without distance rolloff
    auto gs_pos = compute_spatial_gains(1, lpos, lfwd, {10.0f, 0.0f, 0.0f}, 1.0f, 5.0f, 30.0f, true);
    auto gs_neg = compute_spatial_gains(1, lpos, lfwd, {-10.0f, 0.0f, 0.0f}, 1.0f, 5.0f, 30.0f, true);
    assert(!gs_pos.culled && !gs_neg.culled);
    assert(std::fabs(gs_pos.left - gs_neg.right) < 1e-4f);
    assert(std::fabs(gs_pos.left - gs_pos.right) > 0.5f);
}

void test_polyphony_and_handles() {
    audio_mixer::Mixer mixer(44100);
    auto clip = make_dc_clip(2205, 0.1f, 22050, 1);  // 100 ms at 22050 Hz

    // Launch 20 distinct simultaneous SFX (far past Android's 6-slot ceiling).
    std::vector<int> handles;
    for (int i = 0; i < 20; ++i) {
        int h = mixer.play_sfx("sfx_" + std::to_string(i), clip, 0, {}, 5.0f, 30.0f);
        assert(h > 0);
        handles.push_back(h);
    }
    assert(mixer.active_sfx_count() == 20);
    assert(mixer.is_playing(handles[0], "sfx_0"));
    assert(mixer.is_playing(-1, "sfx_19"));

    // Stop one by handle, verify only that one stops.
    mixer.stop_sfx(handles[0], "sfx_0");
    assert(!mixer.is_playing(handles[0], "sfx_0"));
    assert(mixer.is_playing(handles[1], "sfx_1"));

    // Mix 500 ms -> all 100 ms clips finish cleanly and output returns to silence.
    std::vector<std::int16_t> out(4410 * 2);
    mixer.mix_s16(out.data(), 4410);  // first 100 ms: non-silent & limited cleanly
    assert(out[0] > 1000 && out[0] <= 32767);
    mixer.mix_s16(out.data(), 4410);  // next 100 ms: finished -> silent
    assert(mixer.active_sfx_count() == 0);
    assert(out[4409 * 2] == 0);
}

void test_vo_chaining_and_looping() {
    audio_mixer::Mixer mixer(44100);
    auto vo_clip = make_dc_clip(2205, 0.5f, 22050, 1);  // 100 ms
    mixer.play_vo("vo_part1", "vo_part2", vo_clip);
    assert(mixer.is_playing(-1, "vo_part1"));

    std::string next;
    assert(!mixer.poll_vo_chain(next));

    std::vector<std::int16_t> out(5000 * 2);  // ~113 ms -> VO finishes
    mixer.mix_s16(out.data(), 5000);
    assert(!mixer.is_playing(-1, "vo_part1"));
    assert(mixer.poll_vo_chain(next) && next == "vo_part2");
    assert(!mixer.poll_vo_chain(next));  // consumed once

    // Looped music keeps playing indefinitely until stop_music()
    auto mus = make_dc_clip(256, 0.25f, 22050, 2, true, 64);
    mixer.play_music("bgm_theme", mus);
    mixer.mix_s16(out.data(), 5000);
    assert(out[4999 * 2] > 5000);

    // Pause silences immediately; stop_music ramps cleanly to zero
    mixer.set_music_paused(true);
    mixer.mix_s16(out.data(), 512);
    assert(out[0] == 0 && out[511 * 2] == 0);
    mixer.set_music_paused(false);
    mixer.stop_music();
    mixer.mix_s16(out.data(), 1024);
    assert(out[1023 * 2] == 0);
}

void test_output_rate_and_buffer_frames() {
    assert(audio_mixer::sanitize_buffer_frames(0) == 512);
    assert(audio_mixer::sanitize_buffer_frames(-64) == 512);
    assert(audio_mixer::sanitize_buffer_frames(100) == 256);
    assert(audio_mixer::sanitize_buffer_frames(256) == 256);
    assert(audio_mixer::sanitize_buffer_frames(512) == 512);
    assert(audio_mixer::sanitize_buffer_frames(700) == 1024);
    assert(audio_mixer::sanitize_buffer_frames(1024) == 1024);
    assert(audio_mixer::sanitize_buffer_frames(9000) == 4096);

    // 48 kHz native output rate resampling from 22,050 Hz source clip (100 ms -> ~4800 output frames)
    audio_mixer::Mixer mixer(48000);
    auto clip = make_dc_clip(2205, 0.5f, 22050, 1);
    const int h = mixer.play_sfx("rate48", clip, 0, {}, 5.0f, 30.0f);
    assert(h >= 0);
    std::vector<std::int16_t> out(2600 * 2);
    mixer.mix_s16(out.data(), 2400);  // 50 ms -> still playing
    assert(mixer.is_playing(h, "rate48"));
    assert(out[1200 * 2] > 2000);
    mixer.mix_s16(out.data(), 2600);  // 104 ms total -> finished
    assert(!mixer.is_playing(h, "rate48"));
}

void require_ok(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

struct SynthFsbClip {
    std::string name;
    std::uint32_t rate;
    std::uint16_t channels;
    std::vector<std::int16_t> pcm;
};

void write_synth_fsb4(const std::filesystem::path& path, const std::vector<SynthFsbClip>& clips) {
    std::vector<std::uint8_t> shdr;
    std::vector<std::uint8_t> payload;
    for (const auto& c : clips) {
        std::vector<std::uint8_t> rec(80, 0);
        rec[0] = 80;  // entry length
        const std::size_t n = std::min<std::size_t>(c.name.size(), 29);
        std::memcpy(rec.data() + 2, c.name.data(), n);
        const std::uint32_t frames = std::uint32_t(c.pcm.size() / c.channels);
        const std::uint32_t bytes = std::uint32_t(c.pcm.size() * 2);
        auto put32 = [&](std::size_t off, std::uint32_t v) {
            rec[off] = std::uint8_t(v & 0xFFu);
            rec[off + 1] = std::uint8_t((v >> 8) & 0xFFu);
            rec[off + 2] = std::uint8_t((v >> 16) & 0xFFu);
            rec[off + 3] = std::uint8_t((v >> 24) & 0xFFu);
        };
        put32(32, frames);
        put32(36, bytes);
        put32(40, 0);
        put32(44, frames > 0 ? frames - 1 : 0);
        put32(48, fsb4::kModePcm16);
        put32(52, c.rate);
        rec[62] = std::uint8_t(c.channels & 0xFFu);
        rec[63] = std::uint8_t((c.channels >> 8) & 0xFFu);
        shdr.insert(shdr.end(), rec.begin(), rec.end());
        for (std::int16_t s : c.pcm) {
            payload.push_back(std::uint8_t(std::uint16_t(s) & 0xFFu));
            payload.push_back(std::uint8_t((std::uint16_t(s) >> 8) & 0xFFu));
        }
    }
    std::vector<std::uint8_t> hdr(48, 0);
    std::memcpy(hdr.data(), "FSB4", 4);
    auto puth = [&](std::size_t off, std::uint32_t v) {
        hdr[off] = std::uint8_t(v & 0xFFu);
        hdr[off + 1] = std::uint8_t((v >> 8) & 0xFFu);
        hdr[off + 2] = std::uint8_t((v >> 16) & 0xFFu);
        hdr[off + 3] = std::uint8_t((v >> 24) & 0xFFu);
    };
    puth(4, std::uint32_t(clips.size()));
    puth(8, std::uint32_t(shdr.size()));
    puth(12, std::uint32_t(payload.size()));
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(hdr.data()), std::streamsize(hdr.size()));
    f.write(reinterpret_cast<const char*>(shdr.data()), std::streamsize(shdr.size()));
    f.write(reinterpret_cast<const char*>(payload.data()), std::streamsize(payload.size()));
}

void test_fsb_library_and_playback() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "deadspace_fsb_library_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    struct Cleanup {
        fs::path p;
        ~Cleanup() { std::error_code e; fs::remove_all(p, e); }
    } cleanup{tmp};

    write_synth_fsb4(tmp / "weapons.fsb", {
        {"fire_loop", 44100, 1, std::vector<std::int16_t>(4410, 16384)},
        {"dup_truncated_name_000000000", 22050, 1, std::vector<std::int16_t>(2205, 8192)},
        {"dup_truncated_name_000000000", 22050, 2, std::vector<std::int16_t>(4410 * 2, 24576)},
    });
    write_synth_fsb4(tmp / "ambient.fsb", {
        {"BurstRifleShellCasings", 26760, 2, std::vector<std::int16_t>(2676 * 2, 12000)},
    });

    fsb_library::Library lib;
    require_ok(lib.index_directory(tmp) == 2, "indexed both synthetic FSB4 banks");
    require_ok(lib.bank_count() == 2 && lib.clip_count() == 4, "exact bank and clip counts");
    require_ok(fsb_library::Library::is_explicit_ref("fsb://weapons.fsb#fire_loop"), "fsb:// detected");
    require_ok(fsb_library::Library::is_explicit_ref("weapons.fsb#2"), "bank.fsb#index detected");
    require_ok(!fsb_library::Library::is_explicit_ref("published/sounds/sfx/fire_loop.sps"), "sps not explicit fsb");

    // Explicit bank+name, bank+index disambiguation, and case-insensitive stem fallback.
    const auto* e_fire = lib.find("fsb://weapons.fsb#FIRE_LOOP");
    require_ok(e_fire != nullptr && e_fire->sample.sample_rate == 44100 && e_fire->sample.duration_ms() == 100,
               "explicit bank+name resolved with O(1) duration");
    const auto* e_idx2 = lib.find("weapons.fsb#2");
    require_ok(e_idx2 != nullptr && e_idx2->sample.channels == 2 && e_idx2->sample.duration_ms() == 200,
               "index disambiguates duplicate 30-char truncated FSB4 names");
    const auto* e_stem = lib.find("published/sounds/ambient/burstrifleshellcasings.sps");
    require_ok(e_stem != nullptr && e_stem->bank_name == "ambient.fsb" && e_stem->sample.sample_rate == 26760,
               "missing sps falls back to FSB4 by stem");

    // Seek-based decode straight into audio_mixer::Mixer at 48 kHz with loop override.
    auto clip = std::make_shared<audio_mixer::Clip>();
    std::string err;
    require_ok(lib.load_clip(*e_fire, *clip, true, &err), "load_clip succeeded");
    require_ok(clip->loop && clip->frame_count == 4410 && clip->sample_rate == 44100, "clip metadata exact");
    require_ok(std::fabs(clip->samples[0] - 0.5f) < 1e-4f, "PCM16 16384 converts to 0.5f");

    audio_mixer::Mixer mixer(48000);
    const int h = mixer.play_sfx("fire_loop", clip, 0, {}, 5.0f, 30.0f);
    require_ok(h >= 0, "FSB4 clip plays in host mixer");
    std::vector<std::int16_t> out(9600 * 2);  // 200 ms > 100 ms clip -> verifies seamless looping
    mixer.mix_s16(out.data(), 9600);
    require_ok(mixer.is_playing(h, "fire_loop"), "looped FSB4 clip remains active past 1x duration");
    require_ok(out[9500 * 2] > 2000, "looped FSB4 clip produces steady non-zero output");
}

void test_mixer_stats_and_reset() {
    audio_mixer::Mixer mixer(48000);
    auto clip = make_dc_clip(4800, 0.25f, 48000, 1, false);

    // Fill all 48 slots + steal 2 more.
    for (int i = 0; i < int(audio_mixer::kMaxSfxVoices) + 2; ++i) {
        const int h = mixer.play_sfx("ev_" + std::to_string(i), clip, 0, {}, 5.0f, 30.0f);
        require_ok(h >= 0, "play_sfx succeeded");
    }
    mixer.play_vo("vo_1", "", clip);
    mixer.play_music("mus_1", clip);

    std::vector<std::int16_t> out(512 * 2);
    mixer.mix_s16(out.data(), 512);
    mixer.mix_s16(out.data(), 512);

    const auto st = mixer.stats();
    require_ok(st.sfx_started == audio_mixer::kMaxSfxVoices + 2, "sfx_started counts all started voices");
    require_ok(st.voices_stolen == 2, "voices_stolen tracks steals past kMaxSfxVoices");
    require_ok(st.peak_sfx_voices == audio_mixer::kMaxSfxVoices, "peak_sfx_voices tracks high-water mark");
    require_ok(st.vo_started == 1 && st.music_started == 1, "vo_started and music_started tracked");
    require_ok(st.callbacks == 2 && st.mixed_frames == 1024, "callbacks and mixed_frames tracked");

    mixer.reset_stats();
    const auto cleared = mixer.stats();
    require_ok(cleared.sfx_started == 0 && cleared.vo_started == 0 && cleared.music_started == 0 &&
                   cleared.voices_stolen == 0 && cleared.peak_sfx_voices == 0 && cleared.callbacks == 0 &&
                   cleared.mixed_frames == 0,
               "reset_stats zeroes all mixer counters");
}

// The Voices option: dialogue and sound effects each follow their own volume.
void test_voice_volume_is_separate() {
    const auto level = [](float sfx, float vo, bool dialogue) {
        audio_mixer::Mixer mixer(44100);
        mixer.set_sfx_volume(sfx);
        mixer.set_vo_volume(vo);
        const auto clip = make_dc_clip(4410, 0.5f, 44100, 1);
        if (dialogue) mixer.play_vo("line", "", clip);
        else mixer.play_sfx("step", clip, 0, {}, 5.0f, 30.0f);
        std::vector<std::int16_t> out(1024 * 2);
        mixer.mix_s16(out.data(), 1024);
        return int(out[1023 * 2]);
    };
    require_ok(level(0.0f, 1.0f, true) == level(1.0f, 1.0f, true) && level(1.0f, 1.0f, true) > 10000,
               "Sound FX does not change dialogue");
    require_ok(level(1.0f, 0.0f, false) == level(1.0f, 1.0f, false) && level(1.0f, 1.0f, false) > 5000,
               "Voices does not change sound effects");
    require_ok(level(1.0f, 0.0f, true) == 0 && level(0.0f, 1.0f, false) == 0, "each can be silent alone");
    require_ok(std::abs(level(1.0f, 0.5f, true) * 2 - level(1.0f, 1.0f, true)) <= 2, "half is half");

    audio_mixer::Mixer mixer(44100);  // moving it during a line
    mixer.play_vo("line", "", make_dc_clip(44100, 0.5f, 44100, 1));
    std::vector<std::int16_t> out(2048 * 2);
    mixer.mix_s16(out.data(), 2048);
    mixer.set_vo_volume(0.0f);
    mixer.mix_s16(out.data(), 2048);
    require_ok(out[2047 * 2] == 0 && mixer.is_playing(-1, "line"), "a line goes on silently");
    mixer.set_vo_volume(1.0f);
    mixer.mix_s16(out.data(), 2048);
    require_ok(out[2047 * 2] > 10000, "and can be heard again");
}

}  // namespace

int main() {
    test_spatial_math();
    test_polyphony_and_handles();
    test_vo_chaining_and_looping();
    test_output_rate_and_buffer_frames();
    test_fsb_library_and_playback();
    test_mixer_stats_and_reset();
    test_voice_volume_is_separate();
    std::puts("audio_mixer_tests: PASS");
    return 0;
}
