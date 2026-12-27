#include "native_audio.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio_mixer.h"
#include "cpu.h"
#include "elf_loader.h"
#include "fsb_library.h"
#include "game_codecs.h"
#include "hle/hle.h"
#include "host_file.h"
#include "ipad_assets.h"
#include "ipad_sounds.h"
#include "log.h"
#include "memory.h"
#include "settings.h"
#include "sound_base_patch.h"
#include "sps_decode.h"
#include "sps_scan.h"

namespace native_audio {

namespace {

constexpr u32 kFnvOffset = 0x811c9dc5u;
constexpr u32 kFnvPrime = 0x01000193u;
constexpr u32 kCatSfxHashA = 0x5c770db7u;
constexpr u32 kCatSfxHashB = 0x17705d3eu;
constexpr u32 kCatMusicHash = 0xedf036d6u;

bool g_requested = true;
bool g_active = false;
bool g_initialized = false;

std::size_t g_sps_decoded = 0;
std::size_t g_fsb_decoded = 0;
std::size_t g_missing_clips = 0;
std::size_t g_failed_decodes = 0;

SDL_AudioDeviceID g_dev = 0;
audio_mixer::Mixer g_mixer(44100);

std::mutex g_dump_mu;
std::FILE* g_dump_file = nullptr;
std::string g_dump_path;

std::unordered_map<std::string, sound_base::Record> g_records;
fsb_library::Library g_fsb_lib;
fsb_library::Library g_ipad_banks;  // a sound missing on Android is not looked up here
std::unordered_map<std::string, std::shared_ptr<const audio_mixer::Clip>> g_clip_cache;
std::unordered_map<std::string, u32> g_duration_cache;
std::unordered_map<std::string, std::size_t> g_last_variant;
std::string g_current_music_event;
std::string g_queued_music_event;
std::shared_ptr<const audio_mixer::Clip> g_current_music_clip;
std::mt19937 g_rng(0xD3AD5A5Eu);

u32 fn_tweaks_get = 0;
u32 fn_app_inst = 0;
u32 fn_world_layer = 0;

constexpr const char* kVoiceVolumeKey = "voice_volume";
constexpr const char* kHeadphone3dKey = "headphone_3d";
int stored_voice_volume() { return std::min(settings::get_int(kVoiceVolumeKey, -1), 100); }  // -1: follows Sound FX

u32 fnv1a_cstr(const char* s) {
    if (!s || !*s) return 0;
    u32 h = kFnvOffset;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        h = (h * kFnvPrime) ^ u32(*p);
    }
    return h;
}

// Reads Android eastl::basic_string<wchar_t> (2-byte UTF-16LE code units) as ASCII.
std::string read_guest_wstring(u32 str_addr) {
    if (!str_addr || !mem::range_mapped(str_addr, 8)) return {};
    const u32 begin = mem::r32(str_addr);
    const u32 end = mem::r32(str_addr + 4);
    if (!begin || end <= begin) return {};
    const u32 bytes = end - begin;
    if (bytes > 4096 || (bytes & 1u) != 0 || !mem::range_mapped(begin, bytes)) return {};
    const std::size_t count = bytes / 2;
    std::string out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const u16 ch = mem::r16(begin + u32(i * 2));
        if (ch == 0) break;
        out.push_back(char(ch & 0x7Fu));
    }
    return out;
}

audio_mixer::Vec3 read_guest_vec3(u32 addr) {
    if (!addr || !mem::range_mapped(addr, 12)) return {};
    float v[3];
    std::memcpy(v, mem::host(addr), 12);
    return {v[0], v[1], v[2]};
}

bool sound_enabled_in_tweaks() {
    if (!fn_tweaks_get) return true;
    const u32 tw = cpu::call(fn_tweaks_get);
    if (!tw || !mem::range_mapped(tw + 0xf54, 1)) return true;
    return mem::r8(tw + 0xf54) != 0;
}

// Mirrors im::SoundManager::UpdateSFXPos() camera lookup from Application::getWorldLayer().
bool read_listener(audio_mixer::Vec3& pos_out, audio_mixer::Vec3& fwd_out) {
    if (!fn_app_inst || !fn_world_layer) return false;
    const u32 app = cpu::call(fn_app_inst);
    if (!app || !mem::range_mapped(app, 4)) return false;
    const u32 wl_ref = cpu::call(fn_world_layer, {app});
    if (!wl_ref || !mem::range_mapped(wl_ref, 4)) return false;
    const u32 wl = mem::r32(wl_ref);
    if (!wl || !mem::range_mapped(wl + 0x58, 4)) return false;
    const u32 cam_holder = mem::r32(wl + 0x58);
    if (!cam_holder || !mem::range_mapped(cam_holder + 0x28, 4)) return false;
    const u32 cam = mem::r32(cam_holder + 0x28);
    if (!cam || !mem::range_mapped(cam + 0x24, 4)) return false;

    float pos[3], tgt[3];
    std::memcpy(pos, mem::host(cam + 0x08), 12);
    std::memcpy(tgt, mem::host(cam + 0x18), 12);
    pos_out = {pos[0], pos[1], pos[2]};
    fwd_out = {tgt[0] - pos[0], tgt[1] - pos[1], tgt[2] - pos[2]};
    return true;
}

std::string resolve_sps_path(const std::string& sb_rel) {
    std::string p = sb_rel;
    while (p.starts_with("../")) p.erase(0, 3);
    while (p.starts_with("./")) p.erase(0, 2);
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    if (!p.starts_with("published/")) p = "published/sounds/" + p;
    return hle::g_assets_dir + "/" + p;
}

std::vector<u8> read_host_bytes(const std::string& path, std::size_t max_bytes = 0) {
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    const long end = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (end <= 0) {
        std::fclose(f);
        return {};
    }
    std::size_t n = std::size_t(end);
    if (max_bytes > 0 && n > max_bytes) n = max_bytes;
    std::vector<u8> buf(n);
    const std::size_t got = std::fread(buf.data(), 1, n, f);
    std::fclose(f);
    buf.resize(got);
    return buf;
}

std::shared_ptr<const audio_mixer::Clip> load_fsb_clip(const std::string& key, const fsb_library::Entry& entry,
                                                       bool cache, bool loop_override) {
    const std::string cache_key = loop_override ? (key + "#loop") : key;
    if (cache) {
        auto it = g_clip_cache.find(cache_key);
        if (it != g_clip_cache.end()) return it->second;
    }
    auto clip = std::make_shared<audio_mixer::Clip>();
    std::string err;
    if (!g_fsb_lib.load_clip(entry, *clip, loop_override, &err)) {
        ++g_failed_decodes;
        LOGW("native audio: failed to decode FSB4 %s#%s: %s", entry.bank_name.c_str(), entry.sample.name.c_str(),
             err.c_str());
        if (cache) g_clip_cache[cache_key] = nullptr;
        return nullptr;
    }
    ++g_fsb_decoded;
    if (cache) g_clip_cache[cache_key] = clip;
    return clip;
}

std::shared_ptr<const audio_mixer::Clip> load_sps_clip(const std::string& sb_rel, bool cache) {
    if (cache) {
        auto it = g_clip_cache.find(sb_rel);
        if (it != g_clip_cache.end()) return it->second;
    }
    if (const auto* event = ipad_sounds::find(sb_rel)) {
        auto clip = std::make_shared<audio_mixer::Clip>();
        std::string err;
        if (ipad_sounds::load(g_ipad_banks, *event, *clip, &err)) {
            ++g_fsb_decoded;
        } else {
            ++g_failed_decodes;
            LOGW("native audio: failed to decode the iPad's %s: %s", sb_rel.c_str(), err.c_str());
            clip = nullptr;
        }
        if (cache) g_clip_cache[sb_rel] = clip;
        return clip;
    }
    if (fsb_library::Library::is_explicit_ref(sb_rel)) {
        const auto* entry = g_fsb_lib.find(sb_rel);
        if (!entry) {
            ++g_missing_clips;
            LOGW("native audio: missing FSB4 clip %s", sb_rel.c_str());
            if (cache) g_clip_cache[sb_rel] = nullptr;
            return nullptr;
        }
        return load_fsb_clip(sb_rel, *entry, cache, false);
    }
    const std::string full = resolve_sps_path(sb_rel);
    const std::vector<u8> raw = read_host_bytes(full);
    if (raw.empty()) {
        if (const auto* entry = g_fsb_lib.find(sb_rel)) {
            return load_fsb_clip(sb_rel, *entry, cache, false);
        }
        ++g_missing_clips;
        LOGW("native audio: missing clip %s", full.c_str());
        if (cache) g_clip_cache[sb_rel] = nullptr;
        return nullptr;
    }
    sps_decode::Header hdr;
    std::vector<float> fpcm;
    std::string err;
    const bool ours = !sps_decode::parse_header(raw.data(), raw.size(), hdr) || sps_decode::can_decode(hdr.codec);
    if (!(ours ? sps_decode::decode_float : game_codecs::decode_float)(raw.data(), raw.size(), hdr, fpcm, &err)) {
        ++g_failed_decodes;
        LOGW("native audio: failed to decode %s: %s", full.c_str(), err.c_str());
        if (cache) g_clip_cache[sb_rel] = nullptr;
        return nullptr;
    }
    ++g_sps_decoded;
    auto clip = std::make_shared<audio_mixer::Clip>();
    clip->sample_rate = hdr.sample_rate;
    clip->channels = hdr.channels;
    clip->frame_count = u32(fpcm.size() / std::max<u16>(1, hdr.channels));
    clip->loop = hdr.has_loop;
    clip->loop_start = hdr.loop_start;
    clip->samples = std::move(fpcm);
    if (cache) g_clip_cache[sb_rel] = clip;
    return clip;
}

const std::string* pick_variant(const sound_base::Record& rec) {
    if (rec.files.empty()) return nullptr;
    if (rec.files.size() == 1) return &rec.files[0];
    std::uniform_int_distribution<std::size_t> dist(0, rec.files.size() - 1);
    std::size_t idx = dist(g_rng);
    auto it = g_last_variant.find(rec.name);
    if (it != g_last_variant.end() && it->second == idx) {
        idx = (idx + 1 + (dist(g_rng) % (rec.files.size() - 1))) % rec.files.size();
    }
    g_last_variant[rec.name] = idx;
    return &rec.files[idx];
}

void sdl_audio_callback(void*, Uint8* stream, int len) {
    if (!stream || len <= 0) return;
    const std::size_t frames = std::size_t(len) / (2 * sizeof(std::int16_t));
    auto* out = reinterpret_cast<std::int16_t*>(stream);
    g_mixer.mix_s16(out, frames);

    std::lock_guard<std::mutex> lk(g_dump_mu);
    if (g_dump_file) {
        std::fwrite(out, 1, frames * 2 * sizeof(std::int16_t), g_dump_file);
    }
}

// The sounds only the iPad has, as further entries of soundBase.sb. An edited one may have its own.
void add_ipad_events() {
    g_ipad_banks.clear();
    if (ipad_assets::directory().empty()) return;
    const auto sounds = host_file::path(ipad_assets::directory()) / "published" / "sounds";
    for (const char* bank : ipad_sounds::kBanks) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(sounds / bank, ec)) g_ipad_banks.index_file(sounds / bank);
    }
    unsigned added = 0;
    for (const auto& event : ipad_sounds::kEvents) {
        if (!ipad_sounds::available(g_ipad_banks, event)) continue;
        sound_base::Record rec;
        rec.name = event.name;
        rec.mode = 1, rec.min_range = 5, rec.max_range = 30;  // as the other weapons
        rec.files = {rec.name};
        added += g_records.emplace(rec.name, rec).second;
    }
    if (added) LOGI("native audio: added %u sound(s) from the iPad's banks", added);
}

void ensure_initialized() {
    if (g_initialized) return;
    g_initialized = true;

    const std::string sb_path = hle::g_assets_dir + "/published/sounds/soundBase.sb";
    std::vector<sound_base::Record> records;
    if (sound_base::parse(read_host_bytes(sb_path), records)) {
        auto exists = [](const std::string& rel) {
            std::error_code ec;
            return std::filesystem::is_regular_file(host_file::path(hle::g_assets_dir + "/" + rel), ec);
        };
        auto patched = sound_base::patch_dialogue_chains(records, exists);
        if (patched.modified) {
            LOGI("native audio: soundBase repaired %u dialogue chain(s), added %u orphan VO entry(s)",
                 unsigned(patched.chains_linked), unsigned(patched.records_added));
        }
        g_records.clear();
        g_records.reserve(records.size());
        for (auto& rec : records) {
            g_records[rec.name] = std::move(rec);
        }
        LOGI("native audio: loaded %u soundBase records", unsigned(g_records.size()));
    } else {
        LOGW("native audio: failed to parse %s", sb_path.c_str());
    }

    g_fsb_lib.clear();
    const std::size_t fsb_banks = g_fsb_lib.index_directory(host_file::path(hle::g_assets_dir + "/published/sounds"));
    if (fsb_banks > 0) {
        LOGI("native audio: indexed %u FSB4 clip(s) across %u bank(s)",
             unsigned(g_fsb_lib.clip_count()), unsigned(fsb_banks));
    }
    add_ipad_events();

    if (!g_dump_path.empty()) {
        std::lock_guard<std::mutex> lk(g_dump_mu);
        if (!g_dump_file) g_dump_file = host_file::open(g_dump_path, "wb");
    }

    SDL_AudioSpec want{}, have{};
    const bool dumping = !g_dump_path.empty();
    const int cfg_buf = settings::get_int("audio_buffer_frames", 0);
    want.freq = int(dumping ? audio_mixer::kDumpOutputRate : audio_mixer::kDefaultOutputRate);
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = audio_mixer::sanitize_buffer_frames(cfg_buf);
    want.callback = sdl_audio_callback;
    const int allowed_changes =
        dumping ? 0 : (SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | (cfg_buf <= 0 ? SDL_AUDIO_ALLOW_SAMPLES_CHANGE : 0));
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, allowed_changes);
    if (!g_dev) {
        LOGE("native audio: SDL_OpenAudioDevice failed: %s", SDL_GetError());
        return;
    }
    const u32 out_rate = u32(have.freq > 0 ? have.freq : want.freq);
    g_mixer.set_output_rate(out_rate);
    g_mixer.set_headphone_3d(headphone_3d());
    SDL_PauseAudioDevice(g_dev, 0);
    LOGI("native audio: SDL2 host mixer started (%u Hz, %d ch, %u frames [%s], %u SFX slots + VO + Music)",
         unsigned(out_rate), int(have.channels), unsigned(have.samples),
         cfg_buf > 0 ? "configured" : "auto", unsigned(audio_mixer::kMaxSfxVoices));
}

int play_event_internal(const std::string& name, const audio_mixer::Vec3& pos) {
    ensure_initialized();
    if (name.empty() || !sound_enabled_in_tweaks()) return -1;
    auto it = g_records.find(name);
    if (it == g_records.end()) return -1;
    const sound_base::Record& rec = it->second;
    const std::string* file = pick_variant(rec);
    if (!file) return -1;

    if (rec.type == 2) {
        auto clip = load_sps_clip(*file, true);
        if (!clip) return -1;
        g_mixer.play_vo(rec.name, rec.next, clip);
        return -1;
    }

    audio_mixer::Vec3 lpos, lfwd;
    if (rec.mode > 0 && !pos.is_zero() && read_listener(lpos, lfwd)) {
        g_mixer.set_listener(lpos, lfwd);
    }
    auto clip = load_sps_clip(*file, true);
    if (!clip) return -1;
    return g_mixer.play_sfx(rec.name, clip, int(rec.mode), pos, float(rec.min_range), float(rec.max_range));
}

void start_music_event(const std::string& name) {
    ensure_initialized();
    if (name.empty() || !sound_enabled_in_tweaks()) {
        g_mixer.stop_music();
        g_current_music_event.clear();
        g_current_music_clip.reset();
        return;
    }
    if (g_mixer.music_volume() <= 0.0f) {
        g_queued_music_event = name;
        g_mixer.stop_music();
        return;
    }
    auto it = g_records.find(name);
    if (it == g_records.end()) return;
    const std::string* file = pick_variant(it->second);
    if (!file) return;
    auto clip = load_sps_clip(*file, false);
    if (!clip) return;
    g_current_music_event = name;
    g_queued_music_event.clear();
    g_current_music_clip = clip;
    g_mixer.play_music(name, clip);
}

// ---------------------------------------------------------------- Guest Hook Handlers

void hk_on_app_create(cpu::Ctx& c) {
    ensure_initialized();
    c.ret(0);
}

void hk_shutdown(cpu::Ctx& c) {
    shutdown();
    c.ret(0);
}

void hk_on_update(cpu::Ctx& c) {
    audio_mixer::Vec3 lpos, lfwd;
    if (read_listener(lpos, lfwd)) {
        g_mixer.set_listener(lpos, lfwd);
    }
    std::string next_vo;
    if (g_mixer.poll_vo_chain(next_vo)) {
        play_event_internal(next_vo, {});
    }
    if (!g_queued_music_event.empty() && g_mixer.music_volume() > 0.0f && sound_enabled_in_tweaks()) {
        const std::string cue = g_queued_music_event;
        start_music_event(cue);
    }
    c.ret(0);
}

void hk_play_sound(cpu::Ctx& c) {
    // static int im::SoundManager::playSound(const wstring& name, const btVector3& pos)
    const std::string name = read_guest_wstring(c.arg(0));
    const audio_mixer::Vec3 pos = read_guest_vec3(c.arg(1));
    const int handle = play_event_internal(name, pos);
    c.ret(u32(handle));
}

void hk_stop_sfx(cpu::Ctx& c) {
    // void im::SoundManager::StopSFX(int handle, wstring& name)
    const int handle = int(c.arg(1));
    const std::string name = read_guest_wstring(c.arg(2));
    g_mixer.stop_sfx(handle, name);
    c.ret(0);
}

void hk_set_sfx_pos(cpu::Ctx& c) {
    // void im::SoundManager::SetSFXPosition(int handle, const wstring& name, const btVector3& pos)
    const int handle = int(c.arg(1));
    const std::string name = read_guest_wstring(c.arg(2));
    const audio_mixer::Vec3 pos = read_guest_vec3(c.arg(3));
    g_mixer.set_sfx_position(handle, name, pos);
    c.ret(0);
}

void hk_is_playing(cpu::Ctx& c) {
    // static bool im::SoundManager::IsSoundPlaying(int handle, const wstring& name)
    const int handle = int(c.arg(0));
    const std::string name = read_guest_wstring(c.arg(1));
    c.ret(g_mixer.is_playing(handle, name) ? 1u : 0u);
}

void hk_get_sfx_length(cpu::Ctx& c) {
    // int im::SoundManager::GetSFXLength(const wstring& name)
    ensure_initialized();
    const std::string name = read_guest_wstring(c.arg(1));
    u32 ms = 0;
    auto dit = g_duration_cache.find(name);
    if (dit != g_duration_cache.end()) {
        ms = dit->second;
    } else {
        auto rit = g_records.find(name);
        if (rit != g_records.end() && !rit->second.files.empty()) {
            const std::string& ref = rit->second.files[0];
            if (const auto* event = ipad_sounds::find(ref)) {
                ms = ipad_sounds::duration_ms(g_ipad_banks, *event);
            } else if (fsb_library::Library::is_explicit_ref(ref)) {
                if (const auto* entry = g_fsb_lib.find(ref)) ms = entry->sample.duration_ms();
            } else {
                const std::vector<u8> head = read_host_bytes(resolve_sps_path(ref), 24);
                sps_decode::Header hdr;
                if (sps_decode::parse_header(head.data(), head.size(), hdr)) {
                    ms = hdr.duration_ms();
                } else if (const auto* entry = g_fsb_lib.find(ref)) {
                    ms = entry->sample.duration_ms();
                }
            }
        }
        g_duration_cache[name] = ms;
    }
    c.ret(ms);
}

void hk_stop_all_one_shots(cpu::Ctx& c) {
    // static void im::SoundManager::stopAllOneShotSounds()
    g_mixer.stop_all_one_shots();
    c.ret(0);
}

void hk_preload_music(cpu::Ctx& c) {
    ensure_initialized();
    c.ret(0);
}

void hk_prompt_music_cue(cpu::Ctx& c) {
    // void im::SoundManager::promptMusicCue(const wstring& name)
    const std::string name = read_guest_wstring(c.arg(1));
    start_music_event(name);
    c.ret(0);
}

void hk_play_music(cpu::Ctx& c) {
    if (!g_queued_music_event.empty() && g_mixer.music_volume() > 0.0f) {
        const std::string cue = g_queued_music_event;
        start_music_event(cue);
    }
    c.ret(0);
}

void hk_stop_music(cpu::Ctx& c) {
    g_queued_music_event.clear();
    g_current_music_event.clear();
    g_current_music_clip.reset();
    g_mixer.stop_music();
    c.ret(0);
}

void hk_pause_music(cpu::Ctx& c) {
    g_mixer.set_music_paused(true);
    c.ret(0);
}

void hk_resume_music(cpu::Ctx& c) {
    g_mixer.set_music_paused(false);
    c.ret(0);
}

void hk_get_cat_volume(cpu::Ctx& c) {
    // float im::SoundManager::getCategoryVolume(const char* cat)
    const u32 h = fnv1a_cstr(c.argstr(1));
    float vol = 0.0f;
    if (h == kCatSfxHashA || h == kCatSfxHashB) vol = g_mixer.sfx_volume();
    else if (h == kCatMusicHash) vol = g_mixer.music_volume();
    c.retf(vol);
}

void hk_set_cat_volume(cpu::Ctx& c) {
    // void im::SoundManager::setCategoryVolume(const char* cat, float vol)
    const u32 sm = c.arg(0);
    const u32 h = fnv1a_cstr(c.argstr(1));
    const float vol = std::clamp(c.argf(2), 0.0f, 1.0f);
    u32 bits = 0;
    std::memcpy(&bits, &vol, 4);
    if (h == kCatSfxHashA || h == kCatSfxHashB) {
        g_mixer.set_sfx_volume(vol);
        const int voices = stored_voice_volume();
        g_mixer.set_vo_volume(voices < 0 ? vol : float(voices) / 100.0f);
        if (sm && mem::range_mapped(sm + 0x98, 4)) mem::w32(sm + 0x98, bits);
    } else if (h == kCatMusicHash) {
        g_mixer.set_music_volume(vol);
        if (sm && mem::range_mapped(sm + 0x9c, 4)) mem::w32(sm + 0x9c, bits);
        if (vol <= 0.0f && !g_current_music_event.empty()) {
            g_queued_music_event = g_current_music_event;
            g_mixer.stop_music();
        } else if (vol > 0.0f && !g_queued_music_event.empty()) {
            const std::string cue = g_queued_music_event;
            start_music_event(cue);
        }
    }
    c.ret(0);
}

void hk_set_cat_paused(cpu::Ctx& c) {
    // void im::SoundManager::setCategoryPaused(const char* cat, bool paused)
    g_mixer.set_sfx_paused(c.arg(2) != 0);
    c.ret(0);
}

void hk_set_cat_mute(cpu::Ctx& c) {
    // void im::SoundManager::setCategoryMute(const char* cat, bool muted)
    g_mixer.set_music_paused(c.arg(2) != 0);
    c.ret(0);
}

// ---------------------------------------------------------------- the Voices option in the original player
// SoundEngine::SetVolume(voice, volume) is given the Sound FX volume for the dialogue slot from these two places.
u32 g_voice_volume_sites[2] = {};
u32 fn_set_volume = 0;
void on_set_volume(cpu::Ctx& c) {
    const int voices = stored_voice_volume();
    if (voices < 0 || (c.lr() != g_voice_volume_sites[0] && c.lr() != g_voice_volume_sites[1])) return;
    const float volume = float(voices) / 100.0f;
    u32 bits = 0;
    std::memcpy(&bits, &volume, 4);
    c.set_reg(1, bits);
}

}  // namespace

void install_voice_volume() {
    const u32 play = elf::find("_ZN2im12SoundManager9playSoundERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEERK9btVector3");
    const u32 category = elf::find("_ZN2im12SoundManager17setCategoryVolumeEPKcf");
    const u32 set = elf::find("_ZN11SoundEngine9SetVolumeEPN2EA5Audio4Core5VoiceEf");
    if (!play || !category || !set || !cpu::hook_entry(set, "SoundEngine::SetVolume", on_set_volume)) {
        LOGW("audio: the Voices option does not work with this game's original player");
        return;
    }
    g_voice_volume_sites[0] = play + 0x15c;
    g_voice_volume_sites[1] = category + 0xa4;
    fn_set_volume = set;
}

bool headphone_3d() { return settings::get_int(kHeadphone3dKey, 0) != 0; }

void set_headphone_3d(bool on) {
    settings::set_int(kHeadphone3dKey, on ? 1 : 0);
    g_mixer.set_headphone_3d(on);
}

int voice_volume() {
    if (const int voices = stored_voice_volume(); voices >= 0) return voices;
    static const u32 fn_settings = elf::find("_ZN8Settings11getInstanceEv"), fn_volume = elf::find("_ZNK8Settings12getSFXVolumeEv");
    if (!fn_settings || !fn_volume) return 75;
    const u32 bits = cpu::call(fn_volume, {cpu::call(fn_settings)});
    float volume = 0;
    std::memcpy(&volume, &bits, 4);
    return std::clamp(int(std::lround(volume * 100.0f)), 0, 100);
}

void set_voice_volume(int percent) {
    percent = std::clamp(percent, 0, 100);
    settings::set_int(kVoiceVolumeKey, percent);
    if (g_active) {
        g_mixer.set_vo_volume(float(percent) / 100.0f);
        return;
    }
    // A line that is being spoken: the dialogue slot is im::SoundManager +0x60, and its voice +4.
    static const u32 fn_manager = elf::find("_ZN2im12SoundManager15getSoundManagerEv");
    if (!fn_set_volume || !fn_manager) return;
    const u32 manager = cpu::call(fn_manager);
    const u32 slot = manager && mem::range_mapped(manager + 0x60, 4) ? mem::r32(manager + 0x60) : 0;
    const u32 voice = slot && mem::range_mapped(slot + 4, 4) ? mem::r32(slot + 4) : 0;
    const float volume = float(percent) / 100.0f;
    u32 bits = 0;
    std::memcpy(&bits, &volume, 4);
    if (voice) cpu::call(fn_set_volume, {voice, bits});
}

void set_requested(bool on) { g_requested = on; }
bool requested() { return g_requested; }
bool active() { return g_active; }

void set_dump_path(const char* path) {
    std::lock_guard<std::mutex> lk(g_dump_mu);
    g_dump_path = path ? path : "";
    if (g_dump_file) {
        std::fclose(g_dump_file);
        g_dump_file = nullptr;
    }
    if (!g_dump_path.empty() && g_initialized) {
        g_dump_file = host_file::open(g_dump_path, "wb");
    }
}

bool install() {
    g_active = false;
    // Edited games may have sounds in other codecs. If the game's own decoder for one is missing, they would be silent,
    // and the players cannot be swapped once the game runs: look before it starts.
    const auto sounds = host_file::path(hle::g_assets_dir) / "published" / "sounds";
    const auto odd = sps_scan::names_and_sizes(sounds) == sps_scan::kStockFiles ? std::nullopt
                                                                                : sps_scan::find_unsupported(sounds);
    if (odd) {
        const bool playable = game_codecs::available(odd->codec);
        LOGI("native audio: %s uses codec 0x%02x (%s); %s", host_file::utf8(odd->file.filename()).c_str(), unsigned(odd->codec),
             sps_scan::original_player_codec(odd->codec),
             playable ? "using the game's own decoder for it" : "only the original player can play it");
        if (!playable) return false;
    }
    fn_tweaks_get = elf::find("_ZN6Tweaks3getEv");
    fn_app_inst = elf::find("_ZN11Application11getInstanceEv");
    fn_world_layer = elf::find("_ZN11Application13getWorldLayerEv");

    struct HookDef {
        const char* sym;
        const char* label;
        cpu::HleFn fn;
    };
    constexpr HookDef kHooks[] = {
        {"_ZN2im12SoundManager19onApplicationCreateEi", "SoundManager::onApplicationCreate", hk_on_app_create},
        {"_ZN2im12SoundManager8shutdownEv", "SoundManager::shutdown", hk_shutdown},
        {"_ZN2im12SoundManager8onUpdateEv", "SoundManager::onUpdate", hk_on_update},
        {"_ZN2im12SoundManager9playSoundERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEERK9btVector3",
         "SoundManager::playSound", hk_play_sound},
        {"_ZN2im12SoundManager7StopSFXEiRN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE", "SoundManager::StopSFX",
         hk_stop_sfx},
        {"_ZN2im12SoundManager14SetSFXPositionEiRKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEERK9btVector3",
         "SoundManager::SetSFXPosition", hk_set_sfx_pos},
        {"_ZN2im12SoundManager14IsSoundPlayingEiRKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE",
         "SoundManager::IsSoundPlaying", hk_is_playing},
        {"_ZN2im12SoundManager12GetSFXLengthERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE",
         "SoundManager::GetSFXLength", hk_get_sfx_length},
        {"_ZN2im12SoundManager20stopAllOneShotSoundsEv", "SoundManager::stopAllOneShotSounds", hk_stop_all_one_shots},
        {"_ZN2im12SoundManager12PreloadMusicEv", "SoundManager::PreloadMusic", hk_preload_music},
        {"_ZN2im12SoundManager14promptMusicCueERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE",
         "SoundManager::promptMusicCue", hk_prompt_music_cue},
        {"_ZN2im12SoundManager9PlayMusicEv", "SoundManager::PlayMusic", hk_play_music},
        {"_ZN2im12SoundManager9stopMusicEv", "SoundManager::stopMusic", hk_stop_music},
        {"_ZN2im12SoundManager21endCurrentMusicPromptEv", "SoundManager::endCurrentMusicPrompt", hk_stop_music},
        {"_ZN2im12SoundManager10pauseMusicEv", "SoundManager::pauseMusic", hk_pause_music},
        {"_ZN2im12SoundManager11resumeMusicEv", "SoundManager::resumeMusic", hk_resume_music},
        {"_ZN2im12SoundManager17getCategoryVolumeEPKc", "SoundManager::getCategoryVolume", hk_get_cat_volume},
        {"_ZN2im12SoundManager17setCategoryVolumeEPKcf", "SoundManager::setCategoryVolume", hk_set_cat_volume},
        {"_ZN2im12SoundManager17setCategoryPausedEPKca", "SoundManager::setCategoryPaused", hk_set_cat_paused},
        {"_ZN2im12SoundManager15setCategoryMuteEPKca", "SoundManager::setCategoryMute", hk_set_cat_mute},
    };

    // Resolve and validate all symbols before patching any guest code so failure leaves legacy audio untouched.
    u32 addrs[sizeof(kHooks) / sizeof(kHooks[0])]{};
    for (std::size_t i = 0; i < sizeof(kHooks) / sizeof(kHooks[0]); ++i) {
        addrs[i] = elf::find(kHooks[i].sym);
        if (!addrs[i]) {
            LOGW("native audio: missing symbol %s", kHooks[i].sym);
            return false;
        }
        if ((addrs[i] & 1u) != 0) {
            LOGW("native audio: unsupported Thumb entry for %s", kHooks[i].label);
            return false;
        }
    }
    for (std::size_t i = 0; i < sizeof(kHooks) / sizeof(kHooks[0]); ++i) {
        if (!cpu::replace_function(addrs[i], kHooks[i].label, kHooks[i].fn)) {
            LOGW("native audio: failed to replace %s", kHooks[i].label);
            return false;
        }
    }
    g_active = true;
    LOGI("native audio: replaced %u im::SoundManager entry points (bypassing EAAudioCore)",
         unsigned(sizeof(kHooks) / sizeof(kHooks[0])));
    return true;
}

int play_event(const std::string& name) { return g_active ? play_event_internal(name, {}) : -1; }

bool has_fsb_clip(const char* ref) {
    if (!g_active || !ref || !*ref) return false;
    ensure_initialized();
    return g_fsb_lib.find(ref) != nullptr;
}

int play_fsb_clip(const char* ref, bool loop, int mode, float x, float y, float z, float min_range, float max_range) {
    if (!g_active || !ref || !*ref) return -1;
    ensure_initialized();
    if (!sound_enabled_in_tweaks()) return -1;
    const auto* entry = g_fsb_lib.find(ref);
    if (!entry) return -1;
    auto clip = load_fsb_clip(std::string("fsb://") + entry->bank_name + "#" + std::to_string(entry->sample_index),
                              *entry, true, loop);
    if (!clip) return -1;
    const audio_mixer::Vec3 pos{x, y, z};
    audio_mixer::Vec3 lpos, lfwd;
    if (mode > 0 && !pos.is_zero() && read_listener(lpos, lfwd)) {
        g_mixer.set_listener(lpos, lfwd);
    }
    return g_mixer.play_sfx(entry->sample.name, clip, mode, pos, min_range, max_range);
}

int play_ipad_clip(const std::string& ref, bool loop, float volume) {
    if (!g_active) return -1;
    ensure_initialized();
    if (!sound_enabled_in_tweaks()) return -1;
    auto it = g_clip_cache.find(ref);
    if (it == g_clip_cache.end()) {
        std::string err = "not in the iPad's banks";
        auto clip = std::make_shared<audio_mixer::Clip>();
        const auto* entry = g_ipad_banks.find(ref);
        if (entry && g_ipad_banks.load_clip(*entry, *clip, false, &err)) {
            ++g_fsb_decoded;
            for (float& sample : clip->samples) sample *= volume;
        } else {
            ++g_missing_clips;
            LOGW("native audio: no clip %s (%s)", ref.c_str(), err.c_str());
            clip = nullptr;
        }
        it = g_clip_cache.emplace(ref, std::move(clip)).first;
    }
    if (!it->second) return -1;
    return g_mixer.play_sfx(ref, it->second, 0, {}, 0.0f, 0.0f, loop);
}

void stop_handle(int handle) {
    if (!g_active || handle < 0) return;
    g_mixer.stop_sfx(handle, {});
}

void shutdown() {
    if (g_dev) {
        SDL_CloseAudioDevice(g_dev);
        g_dev = 0;
    }
    if (g_initialized) {
        const auto st = g_mixer.stats();
        const u32 rate = g_mixer.output_rate();
        const double secs = rate > 0 ? double(st.mixed_frames) / double(rate) : 0.0;
        LOGI("native audio: summary %.1fs mixed (callbacks=%llu, sfx=%llu, vo=%llu, music=%llu, peak_voices=%u/%u, "
             "stolen=%llu, decoded_sps=%u, decoded_fsb=%u, missing=%u, errors=%u)",
             secs, static_cast<unsigned long long>(st.callbacks), static_cast<unsigned long long>(st.sfx_started),
             static_cast<unsigned long long>(st.vo_started), static_cast<unsigned long long>(st.music_started),
             unsigned(st.peak_sfx_voices), unsigned(audio_mixer::kMaxSfxVoices),
             static_cast<unsigned long long>(st.voices_stolen), unsigned(g_sps_decoded), unsigned(g_fsb_decoded),
             unsigned(g_missing_clips), unsigned(g_failed_decodes));
    }
    g_mixer.stop_all();
    g_mixer.reset_stats();
    g_sps_decoded = 0;
    g_fsb_decoded = 0;
    g_missing_clips = 0;
    g_failed_decodes = 0;
    g_current_music_clip.reset();
    g_current_music_event.clear();
    g_queued_music_event.clear();
    g_clip_cache.clear();
    g_duration_cache.clear();
    g_records.clear();
    g_fsb_lib.clear();
    g_ipad_banks.clear();
    g_initialized = false;
    std::lock_guard<std::mutex> lk(g_dump_mu);
    if (g_dump_file) {
        std::fclose(g_dump_file);
        g_dump_file = nullptr;
    }
}

}  // namespace native_audio
