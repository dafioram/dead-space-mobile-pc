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

// ---- Headphone 3D

struct Heard {
    std::vector<float> left, right;
};
double loudness(const std::vector<float>& x) {
    double sum = 0;
    for (const float v : x) sum += double(v) * v;
    return std::sqrt(sum / double(x.size()));
}

// A tone, or a click with hz = 0, from `pos`; the listener is at the origin and looks along +z (+x is to the left).
Heard hear(float hz, audio_mixer::Vec3 pos, bool headphones = true, int mode = 2, std::uint32_t rate = 48000,
           const char* name = "tone") {
    auto clip = std::make_shared<audio_mixer::Clip>();
    clip->sample_rate = rate, clip->channels = 1, clip->frame_count = rate / 2;
    for (std::uint32_t i = 0; i < clip->frame_count; i++)
        clip->samples.push_back(hz > 0.0f ? 0.5f * float(std::sin(6.283185307 * hz * i / rate)) : i == 100 ? 1.0f : 0.0f);
    audio_mixer::Mixer mixer(rate);
    mixer.set_headphone_3d(headphones);
    mixer.play_sfx(name, clip, mode, pos, 5.0f, 30.0f);
    std::vector<std::int16_t> out(rate / 4 * 2);
    mixer.mix_s16(out.data(), rate / 4);
    Heard h;
    for (std::size_t i = 0; i < out.size(); i += 2) h.left.push_back(out[i] / 32767.0f), h.right.push_back(out[i + 1] / 32767.0f);
    return h;
}
int peak_at(const std::vector<float>& x) {
    int best = 0;
    for (int i = 0; i < int(x.size()); i++)
        if (std::fabs(x[std::size_t(i)]) > std::fabs(x[std::size_t(best)])) best = i;
    return best;
}
double db(double a, double b) { return 20.0 * std::log10(a / b); }

void test_headphone_direction() {
    using audio_mixer::Vec3;
    const Vec3 ahead{0, 0, 4}, behind{0, 0, -4}, left{4, 0, 0}, right{-4, 0, 0};
    // straight ahead nothing changes
    for (const float hz : {200.0f, 1000.0f, 6000.0f}) {
        const Heard a = hear(hz, ahead), b = hear(hz, ahead, false);
        require_ok(std::fabs(db(loudness(a.left), loudness(b.left))) < 0.1 && std::fabs(db(loudness(a.right), loudness(b.right))) < 0.1,
                   "a sound ahead is as loud and clear as without it");
    }
    // from the side: later, quieter and duller in the far ear, but never silent there as with panning
    const Heard click = hear(0, left);
    const int late = peak_at(click.right) - peak_at(click.left);
    require_ok(late >= 29 && late <= 34, "0.6 to 0.7 ms later in the far ear");
    require_ok(peak_at(hear(0, right).left) - peak_at(hear(0, right).right) == late, "both sides are alike");
    const Heard low = hear(200, left), high = hear(6000, left);
    const double low_db = db(loudness(low.left), loudness(low.right)), high_db = db(loudness(high.left), loudness(high.right));
    require_ok(low_db > 3 && low_db < 6 && high_db > 12 && high_db < 22, "the head hides high tones from the far ear");
    // behind: duller than ahead, the same in both ears
    const Heard back = hear(6000, behind), front = hear(6000, ahead);
    require_ok(loudness(back.left) == loudness(back.right), "behind is in the middle");
    const double duller = db(loudness(front.left), loudness(back.left)), bass = db(loudness(hear(150, ahead).left), loudness(hear(150, behind).left));
    require_ok(duller > 10 && bass < 0.5, "high tones are weaker from behind, low ones are not");
    const double growl = db(loudness(hear(700, ahead).left), loudness(hear(700, behind).left));
    require_ok(growl > 3.5 && growl < 7, "clearly heard where the monsters' growls are");
    // other output rates
    for (const std::uint32_t rate : {22050u, 44100u, 192000u}) {
        const Heard h = hear(0, left, true, 2, rate);
        require_ok(std::abs((peak_at(h.right) - peak_at(h.left)) - int(0.00065 * rate)) <= int(rate / 24000) + 1, "same delay at any rate");
    }
}

void test_headphone_leaves_the_rest_alone() {
    using audio_mixer::Vec3;
    const Vec3 left{4, 0, 0};
    require_ok(hear(500, left, true, 0).left == hear(500, left, false, 0).left, "sounds without a position are not touched");
    require_ok(hear(500, {}, true).right == hear(500, {}, false).right, "nor are those at no position");
    for (const char* own : {"deadspace/player/attack/attack", "deadspace/player/movement/stomp", "deadspace/plasma_cutter/fire",
                            "deadspace/line_gun/line_gun_fire", "deadspace/ripper/fire", "deadspace/stasis/stasis"}) {
        const Heard on = hear(500, left, true, 2, 48000, own), off = hear(500, left, false, 2, 48000, own);
        require_ok(on.left == off.left && on.right == off.right, "nor are Vandal's own");
    }
    for (const char* other : {"deadspace/slasher/attack", "deadspace/line_gun/line_gun_mine_explode", "deadspace/ripper_blade/spinning",
                              "deadspace/stasis/stasis_impact", "deadspace/props/door/door_open"})
        require_ok(hear(500, left, true, 2, 48000, other).right != hear(500, left, false, 2, 48000, other).right, "all others are");
    const auto line = make_dc_clip(4800, 0.5f, 48000, 1);
    std::vector<std::int16_t> a(2048), b(2048);
    for (const bool on : {false, true}) {
        audio_mixer::Mixer mixer(48000);
        mixer.set_headphone_3d(on);
        mixer.play_vo("line", "", line);
        mixer.play_music("song", line);
        mixer.mix_s16(on ? b.data() : a.data(), 1024);
    }
    require_ok(a == b, "dialogue and music are not touched");
    // directions that cannot be told: at the listener, straight above, and a listener without a direction
    for (const auto& d : {headphone_3d::direction(0, 1, 0, 0, 0), headphone_3d::direction(0, 1, 0.05f, 0, 0), headphone_3d::direction(0, 0, 3, 0, 0)})
        require_ok(d.side == 0.0f && d.front == 1.0f, "as if ahead");
    require_ok(headphone_3d::direction(0, 1, 0, 5, 0).front == 0.0f, "above is neither ahead nor behind");
}

// Turning round, switching the option and stopping while a loud tone plays: no jump that would be heard as a click.
void test_headphone_changes_without_clicks() {
    auto clip = std::make_shared<audio_mixer::Clip>();
    clip->sample_rate = 48000, clip->channels = 1, clip->frame_count = 480, clip->loop = true;
    for (int i = 0; i < 480; i++) clip->samples.push_back(0.9f * float(std::sin(6.283185307 * 200 * i / 48000)));
    audio_mixer::Mixer mixer(48000);
    const int handle = mixer.play_sfx("tone", clip, 2, {4, 0, 0}, 5.0f, 30.0f);
    std::vector<std::int16_t> out(256 * 2);
    int last[2] = {0, 0}, jump = 0;
    for (int block = 0; block < 400; block++) {
        if (block % 20 == 10) mixer.set_headphone_3d(block / 20 % 3 != 0);
        const float turn = float(block) * 0.4f;  // fast: a full turn in 16 blocks
        mixer.set_listener({}, {std::sin(turn), 0, std::cos(turn)});
        if (block == 390) mixer.stop_sfx(handle, "tone");
        mixer.mix_s16(out.data(), 256);
        for (std::size_t i = 0; i < out.size(); i++) {
            if (block > 0 || i > 1) jump = std::max(jump, std::abs(out[i] - last[i & 1]));
            last[i & 1] = out[i];
        }
    }
    require_ok(jump < 900, "no clicks");  // (the tone itself moves by up to 390 per sample)
    require_ok(!mixer.is_playing(handle, "tone") && last[0] == 0 && last[1] == 0 && mixer.active_sfx_count() == 0, "stops");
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
    test_headphone_direction();
    test_headphone_leaves_the_rest_alone();
    test_headphone_changes_without_clicks();
    std::puts("audio_mixer_tests: PASS");
    return 0;
}
