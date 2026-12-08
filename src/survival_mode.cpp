#include "survival_mode.h"

#include <SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "config.h"
#include "cpu.h"
#include "elf_loader.h"
#include "game_patches.h"
#include "guest_util.h"
#include "hle/gles.h"
#include "host_file.h"
#include "input.h"
#include "log.h"
#include "memory.h"
#include "objects.h"
#include "settings.h"
#include "survival_mode_core.h"

namespace survival {

namespace {

namespace fs = std::filesystem;

// Native guest GameMode::GameModeType enum (verified from GameMode*::getMode()).
enum class GameModeType : u32 {
    Map = 0,       // Story / standard map
    Tram = 1,      // Tram sequence
    Boss = 2,      // Boss arena
    Survival = 3,  // iPad Survival Mode
};

// Native GameObjectSpawnZone::State values representing an idle/reusable zone.
enum class SpawnZoneState : u32 {
    Idle = 0,
    Finished = 4,
};

// Native GameObject::Type IDs relevant to Survival Mode.
enum class GameObjectType : u32 {
    Brute = 0x19u,
};

// Native guest object field offsets (verified against libDeadSpace.so).
constexpr u32 kMinValidGuestPtr = 0x10000u;
constexpr u32 kGameObjectTypeOffset = 0x28u;
constexpr u32 kGameObjectActorDataOffset = 0x2cu;
constexpr u32 kActorDataNameBeginOffset = 0x0cu;
constexpr u32 kActorDataNameEndOffset = 0x10u;
constexpr u32 kActorDataMinReadSize = 0x14u;
constexpr u32 kActorNameMaxBytes = 512u;
constexpr u32 kSpawnZoneStateOffset = 0x174u;
constexpr u32 kSpawnZoneReusableOffset = 0x188u;
constexpr u32 kSpawnZoneCurrentEnemyOffset = 0x18cu;
constexpr u32 kSpawnZoneSurvivalFlagOffset = 0x1e0u;
constexpr u32 kPlayerHealthOffset = 0x25cu;
constexpr u32 kTweaksMaxEnemiesOffset = 0x1068u;
constexpr u32 kTweaksMaxWithBruteOffset = 0x106cu;

// Survival Mode runtime tuning & bounds.
constexpr int kMinTweaksMaxEnemies = 2;
constexpr int kMaxTweaksMaxEnemies = 16;
constexpr int kMinTweaksMaxWithBrute = 1;
constexpr int kMaxTweaksMaxWithBrute = 12;
constexpr float kDefaultMaxSpawnRange = 99.0f;
constexpr float kFallbackMinSpawnDistance = 2.5f;
constexpr u64 kDeathDedupWindowMs = 5000u;
constexpr u64 kDeathDedupPruneAgeMs = 10000u;
constexpr std::size_t kDeathDedupPruneThreshold = 64u;
constexpr u32 kEnemySlotAvailable = 1u;
constexpr u32 kRngInitialSeed = 0x53555256u;  // "SURV"
constexpr u32 kArenaSeedSalt = 0x9e3779b9u;

std::string g_ios_assets_dir;
std::array<bool, 4> g_arena_present{};
int g_arena_count = 0;
std::string g_ipad_level_index_path;
int g_startup_arena = 0;

std::mutex g_mu;
std::atomic<bool> g_active{false};
std::atomic<bool> g_pending_survival{false};
std::atomic<bool> g_picker_open{false};
int g_picker_cursor = 0;

int g_active_arena_num = 0;
survival_core::Scheduler g_sched;
bool g_zones_bound = false;
bool g_gear_granted = false;
bool g_gameplay_started = false;
bool g_best_updated = false;
bool g_new_best_time = false;
bool g_new_best_score = false;
float g_pending_heal_frac = 0.0f;
u32 g_last_ticks = 0;
u32 g_bound_world = 0;
std::vector<u32> g_zone_addrs;  // parallel to g_sched.plan().zones
std::unordered_map<u32, u64> g_counted_deaths;  // obj addr -> elapsed_ms of last counted death
std::mt19937 g_rng{kRngInitialSeed};

int g_pending_launch_arena = 0;  // 1..4 to launch on main thread via loadLevelCheated
bool g_pending_retry = false;

// Cached guest function addresses resolved in install().
u32 fn_spawnzone_spawn = 0;
u32 vtbl_spawnzone = 0;
u32 fn_world_keep_alive = 0;
u32 fn_world_obj_alive = 0;
u32 fn_player_allow_spawns = 0;
u32 fn_tweaks_get = 0;
u32 fn_give_weapons = 0;
u32 fn_player_get_health_max = 0;
u32 fn_player_set_health = 0;
u32 fn_app_inst = 0;
u32 fn_load_level_cheated = 0;
u32 g_brute_intro_begin = 0;
u32 g_brute_intro_end = 0;
u32 g_brute_intro_animend_begin = 0;
u32 g_brute_intro_animend_end = 0;

std::shared_ptr<const std::vector<u8>> g_patched_level_index;
std::unordered_map<std::string, std::shared_ptr<const std::vector<u8>>> g_map_cache;

std::vector<u8> read_host_file(const std::string& path) {
    std::vector<u8> out;
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return out;
    u8 buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return out;
}

std::string best_key(const char* metric, int arena_num) {
    return std::string("survival_") + metric + "_0" + std::to_string(arena_num);
}

int get_best_time_sec(int arena_num) { return settings::get_int(best_key("best_time", arena_num), 0); }
int get_best_kills(int arena_num) { return settings::get_int(best_key("best_kills", arena_num), 0); }
int get_best_score(int arena_num) { return settings::get_int(best_key("best_score", arena_num), 0); }

void save_personal_bests_locked() {
    if (g_best_updated || g_active_arena_num < 1 || g_active_arena_num > 4) return;
    g_best_updated = true;
    const int sec = int(g_sched.elapsed_ms() / 1000u);
    const int kills = g_sched.kills();
    const int score = g_sched.score();
    if (sec > get_best_time_sec(g_active_arena_num)) {
        settings::set_int(best_key("best_time", g_active_arena_num), sec);
        g_new_best_time = true;
    }
    if (kills > get_best_kills(g_active_arena_num)) {
        settings::set_int(best_key("best_kills", g_active_arena_num), kills);
    }
    if (score > get_best_score(g_active_arena_num)) {
        settings::set_int(best_key("best_score", g_active_arena_num), score);
        g_new_best_score = true;
    }
}

void on_necromorph_death(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 obj = c.reg(0);
    if (!obj) return;
    bool is_brute = false;
    if (obj >= kMinValidGuestPtr && mem::range_mapped(obj + kGameObjectTypeOffset, 4)) {
        // GameObject::m_type is stored at +0x28 (verified in GameWorld::getObjectAliveCount).
        is_brute = mem::r32(obj + kGameObjectTypeOffset) == static_cast<u32>(GameObjectType::Brute);
    }
    int kills_now = 0;
    int score_now = 0;
    {
        std::lock_guard lk(g_mu);
        const u64 now_ms = g_sched.elapsed_ms();
        auto it = g_counted_deaths.find(obj);
        if (it != g_counted_deaths.end() && now_ms < it->second + kDeathDedupWindowMs) return;
        g_counted_deaths[obj] = now_ms;
        if (g_counted_deaths.size() > kDeathDedupPruneThreshold) {
            for (auto p = g_counted_deaths.begin(); p != g_counted_deaths.end();) {
                if (now_ms >= p->second + kDeathDedupPruneAgeMs) p = g_counted_deaths.erase(p);
                else ++p;
            }
        }
        const float heal_frac = g_sched.record_kill(is_brute);
        if (heal_frac > 0.0f) g_pending_heal_frac = std::min(1.0f, g_pending_heal_frac + heal_frac);
        kills_now = g_sched.kills();
        score_now = g_sched.score();
    }
    if (kills_now <= 5) {
        LOGI("[survival] kill #%d (brute=%d score=%d)", kills_now, is_brute ? 1 : 0, score_now);
    } else {
        LOGD("[survival] kill #%d (brute=%d score=%d)", kills_now, is_brute ? 1 : 0, score_now);
    }
}

void on_player_die(cpu::Ctx&) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(g_mu);
    if (!g_sched.is_dead()) {
        g_sched.mark_dead();
        save_personal_bests_locked();
        LOGI("[survival] player died: arena=%d time=%s kills=%d score=%d", g_active_arena_num,
             survival_core::format_time(g_sched.elapsed_ms()).c_str(), g_sched.kills(), g_sched.score());
    }
}

void on_enemy_query_slot(cpu::Ctx& c) {
    // In Survival Mode, allow all Slashers and Pregnants to enter ActionChasePlayer immediately
    // from anywhere in the arena instead of idling out of LOS behind story mode's 2-slot cap.
    // EnemyManager::requestSlot() stays untouched so simultaneous melee attacks remain capped.
    if (g_active.load(std::memory_order_relaxed)) {
        cpu::skip_function(c, kEnemySlotAvailable);
    }
}

void on_gamemode_map_get_mode(cpu::Ctx& c) {
    // ActionIntroSequenceBrute::start/onAnimWindow* already contain EA's native Survival check
    // (world->m_gameMode->getMode() == GameModeType::Survival) to skip camera hijacking, FOV
    // overrides, and player freezing while the Waterworks Brute jumps down and roars. Return
    // Survival only for those callers so Android's stripped LayerGameWorld paths stay untouched.
    if (g_active.load(std::memory_order_relaxed)) {
        const u32 lr = c.lr();
        if (lr >= g_brute_intro_begin && lr < g_brute_intro_end) {
            c.ret(static_cast<u32>(GameModeType::Survival));
            return;
        }
    }
    c.ret(static_cast<u32>(GameModeType::Map));
}

void on_brute_intro_cleanup(cpu::Ctx& c) {
    // ActionIntroSequenceBrute::onAnimEnd unconditionally resets the camera to mode 2 and clears
    // all player freeze flags. In Survival Mode we never locked the camera or froze the player,
    // so skip those calls to avoid yanking the camera out of aiming or breaking active grapples.
    if (g_active.load(std::memory_order_relaxed)) {
        const u32 lr = c.lr();
        if (lr >= g_brute_intro_animend_begin && lr < g_brute_intro_animend_end) {
            cpu::skip_function(c, 0);
        }
    }
}

void bind_spawn_zones_locked(u32 world) {
    g_bound_world = world;
    g_zones_bound = true;
    const auto& zones = g_sched.plan().zones;
    g_zone_addrs.assign(zones.size(), 0);
    if (!world) return;

    // Map actor_name -> GameObjectSpawnZone* directly from GameWorld::m_objects without
    // calling getObjectByActorName (which returns an sret shared_ptr that would leak refcounts).
    // Layout verified in GameWorld::getObjectByActorName: obj+0x2c -> ActorData*, +0x0c/+0x10 -> wstring begin/end.
    std::unordered_map<std::string, u32> by_actor;
    for (u32 obj : objs::world_objects(world)) {
        if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, kSpawnZoneSurvivalFlagOffset + 1)) continue;
        if (vtbl_spawnzone && mem::r32(obj) != vtbl_spawnzone) continue;
        const u32 actor_data = mem::r32(obj + kGameObjectActorDataOffset);
        if (actor_data < kMinValidGuestPtr || !mem::range_mapped(actor_data, kActorDataMinReadSize)) continue;
        const u32 p = mem::r32(actor_data + kActorDataNameBeginOffset);
        const u32 e = mem::r32(actor_data + kActorDataNameEndOffset);
        if (!p || e <= p || (e - p) > kActorNameMaxBytes || !mem::range_mapped(p, e - p)) continue;
        std::string name;
        name.reserve((e - p) / 2);
        for (u32 q = p; q < e; q += 2) name += char(mem::r16(q));
        if (!name.empty()) by_actor.emplace(std::move(name), obj);
    }

    int bound = 0;
    for (std::size_t i = 0; i < zones.size(); ++i) {
        auto it = by_actor.find(zones[i].actor_name);
        if (it != by_actor.end()) {
            const u32 addr = it->second;
            g_zone_addrs[i] = addr;
            // Mark spawn zone infinitely reusable so endSpawning() resets state to 0 instead of destroying it.
            mem::w8(addr + kSpawnZoneReusableOffset, 1);
            mem::w8(addr + kSpawnZoneSurvivalFlagOffset, 1);
            ++bound;
        }
    }
    LOGI("[survival] bound %d/%zu native GameObjectSpawnZone instances (%zu waves)", bound, zones.size(),
         g_sched.plan().waves.size());
}

std::string format_picker_row(int i) {
    const auto& a = survival_core::kArenas[std::size_t(i)];
    char line[128];
    if (g_arena_present[std::size_t(i)]) {
        const int bt = get_best_time_sec(a.number);
        const int bs = get_best_score(a.number);
        if (bt > 0 || bs > 0) {
            std::snprintf(line, sizeof line, "%d. %-13s (%s)  BEST %s / %d", a.number, a.title, a.env_desc,
                          survival_core::format_time(u64(bt) * 1000u).c_str(), bs);
        } else {
            std::snprintf(line, sizeof line, "%d. %-13s (%s)", a.number, a.title, a.env_desc);
        }
    } else {
        std::snprintf(line, sizeof line, "%d. %-13s (MISSING)", a.number, a.title);
    }
    return line;
}

struct PickerLayout {
    float px = 2.0f;
    float bx = 0.0f;
    float by = 0.0f;
    float box_w = 0.0f;
    float box_h = 0.0f;
    float row0_y = 0.0f;
    float row_h = 0.0f;
    const char* header = "// SURVIVAL MODE (IPAD ARENAS)";
    const char* footer = "ENTER / CLICK / 1-4: LAUNCH   F4 / ESC: CLOSE   STORY SAVES PROTECTED";
};

PickerLayout compute_picker_layout(float sw, float sh) {
    PickerLayout l;
    l.px = std::max(1.5f, sh / 300.0f);
    float max_w = hle::overlay_text(-10000, -10000, l.px * 1.15f, l.header, 0);
    max_w = std::max(max_w, hle::overlay_text(-10000, -10000, l.px * 0.8f, l.footer, 0));
    for (int i = 0; i < 4; ++i) {
        const std::string row = format_picker_row(i);
        max_w = std::max(max_w, hle::overlay_text(-10000, -10000, l.px, row.c_str(), 0));
    }
    l.box_w = std::min(sw - 16.0f * l.px, max_w + 22.0f * l.px);
    l.row_h = 16.0f * l.px;
    l.box_h = 26.0f * l.px + 4.0f * l.row_h + 16.0f * l.px;
    l.bx = (sw - l.box_w) * 0.5f;
    l.by = (sh - l.box_h) * 0.5f;
    l.row0_y = l.by + 24.0f * l.px;
    return l;
}

void trigger_level_load_now(int arena_num) {
    const auto* arena = survival_core::find_arena_by_number(arena_num);
    if (!arena || !arena_available(arena_num)) return;
    if (!fn_app_inst || !fn_load_level_cheated) {
        LOGW("[survival] cannot load %s: Application::loadLevelCheated unavailable", arena->level_id);
        return;
    }
    g_pending_survival.store(true, std::memory_order_relaxed);
    LOGI("[survival] launching arena %d (%s / %s)", arena->number, arena->title, arena->level_id);
    cpu::call(fn_load_level_cheated, {cpu::call(fn_app_inst, {}), guest::wstring(arena->level_id)});
}

}  // namespace

void init(const std::string& ios_assets_dir) {
    std::lock_guard lk(g_mu);
    g_ios_assets_dir = ios_assets_dir;
    g_arena_present = {};
    g_arena_count = 0;
    g_ipad_level_index_path.clear();
    g_patched_level_index.reset();
    g_map_cache.clear();
    if (ios_assets_dir.empty()) return;

    std::error_code ec;
    const fs::path li_path = host_file::path(ios_assets_dir) / "published" / "data" / "level_index.sb";
    if (!fs::is_regular_file(li_path, ec)) return;
    g_ipad_level_index_path = host_file::utf8(li_path);

    for (std::size_t i = 0; i < survival_core::kArenas.size(); ++i) {
        const fs::path mp = host_file::path(ios_assets_dir) / "published" / "maps" / survival_core::kArenas[i].map_file;
        if (fs::is_regular_file(mp, ec)) {
            g_arena_present[i] = true;
            ++g_arena_count;
        }
    }
    if (g_arena_count > 0) {
        LOGI("[survival] %d/4 iPad Survival arenas available (press F4 or use /survival, --survival 1..4)", g_arena_count);
    }
}

void install() {
    fn_spawnzone_spawn = elf::find("_ZN19GameObjectSpawnZone5spawnEv");
    if (u32 v = elf::find("_ZTV19GameObjectSpawnZone")) vtbl_spawnzone = v + 8;
    fn_world_keep_alive = elf::find("_ZN9GameWorld22getSpawnKeepAliveCountEv");
    fn_world_obj_alive = elf::find("_ZN9GameWorld19getObjectAliveCountEN10GameObject4TypeE");
    fn_player_allow_spawns = elf::find("_ZNK18GameObjectPlayable11allowSpawnsEv");
    fn_tweaks_get = elf::find("_ZN6Tweaks3getEv");
    fn_give_weapons = elf::find("_ZN18GameObjectPlayable19debugGiveAllWeaponsEv");
    fn_player_get_health_max = elf::find("_ZNK18GameObjectPlayable12getHealthMaxEv");
    fn_player_set_health = elf::find("_ZN18GameObjectPlayable9setHealthEfa");
    fn_app_inst = elf::find("_ZN11Application11getInstanceEv");
    fn_load_level_cheated =
        elf::find("_ZN11Application16loadLevelCheatedEN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");

    const std::pair<const char*, const char*> death_hooks[] = {
        {"_ZN20GameObjectNecromorph18startDeathSequenceEv", "GameObjectNecromorph::startDeathSequence"},
        {"_ZN16GameObjectLurker18startDeathSequenceEv", "GameObjectLurker::startDeathSequence"},
        {"_ZN20GameObjectNecromorph7onDeathEv", "GameObjectNecromorph::onDeath"},
        {"_ZN15GameObjectBrute7onDeathEv", "GameObjectBrute::onDeath"},
        {"_ZN18GameObjectPregnant7onDeathEv", "GameObjectPregnant::onDeath"},
        {"_ZN15GameObjectSwarm9killSwarmEv", "GameObjectSwarm::killSwarm"},
    };
    for (const auto& [sym, label] : death_hooks) {
        if (u32 fn = elf::find(sym)) {
            if (!cpu::hook_entry(fn, label, on_necromorph_death))
                LOGW("[survival] could not hook %s", label);
        }
    }
    if (u32 fn = elf::find("_ZN18GameObjectPlayable3dieENS_11DeathMethodE")) {
        if (!cpu::hook_entry(fn, "GameObjectPlayable::die", on_player_die))
            LOGW("[survival] could not hook GameObjectPlayable::die");
    }
    if (u32 fn = elf::find("_ZN12EnemyManager9querySlotENS_8SlotTypeE")) {
        if (!cpu::hook_entry(fn, "EnemyManager::querySlot", on_enemy_query_slot))
            LOGW("[survival] could not hook EnemyManager::querySlot");
    }

    // Locate ActionIntroSequenceBrute code ranges for non-blocking Survival Brute intros.
    u32 intro_lo = ~0u, intro_hi = 0;
    for (const auto& sym : elf::g_game.symbols) {
        if (sym.size == 0) continue;
        if (sym.name == "_ZN2ai24ActionIntroSequenceBrute5startEv" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute17onAnimWindowStartERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3D" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute15onAnimWindowEndERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3D" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute18onAnimWindowUpdateERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3Df") {
            intro_lo = std::min(intro_lo, sym.addr);
            intro_hi = std::max(intro_hi, sym.addr + sym.size);
        } else if (sym.name == "_ZN2ai24ActionIntroSequenceBrute9onAnimEndEP12AnimPlayer3Daa") {
            g_brute_intro_animend_begin = sym.addr;
            g_brute_intro_animend_end = sym.addr + sym.size;
        }
    }
    if (intro_lo < intro_hi) {
        g_brute_intro_begin = intro_lo;
        g_brute_intro_end = intro_hi;
        if (u32 fn = elf::find("_ZNK11GameModeMap7getModeEv")) {
            if (!cpu::replace_function(fn, "GameModeMap::getMode", on_gamemode_map_get_mode))
                LOGW("[survival] could not replace GameModeMap::getMode");
        }
    }
    if (g_brute_intro_animend_begin < g_brute_intro_animend_end) {
        if (u32 fn = elf::find("_ZN16CameraController13setModeInterpENS_4ModeEi")) {
            if (!cpu::hook_entry(fn, "CameraController::setModeInterp", on_brute_intro_cleanup))
                LOGW("[survival] could not hook CameraController::setModeInterp");
        }
        if (u32 fn = elf::find("_ZN18GameObjectPlayable13setFreezeFlagEia")) {
            if (!cpu::hook_entry(fn, "GameObjectPlayable::setFreezeFlag", on_brute_intro_cleanup))
                LOGW("[survival] could not hook GameObjectPlayable::setFreezeFlag");
        }
    }
}

bool available() { return g_arena_count > 0; }
int available_arena_count() { return g_arena_count; }
bool arena_available(int n) { return n >= 1 && n <= 4 && g_arena_present[std::size_t(n - 1)]; }
bool is_active() { return g_active.load(std::memory_order_relaxed); }
bool suppress_campaign_saves() {
    return g_active.load(std::memory_order_relaxed) || g_pending_survival.load(std::memory_order_relaxed);
}
bool picker_open() { return g_picker_open.load(std::memory_order_relaxed); }

void set_startup_arena(int n) {
    if (const auto* a = survival_core::find_arena_by_number(n)) {
        g_startup_arena = n;
        g_pending_survival.store(true, std::memory_order_relaxed);
        patches::set_level_override(a->level_id);
    }
}

int startup_arena() { return g_startup_arena; }

std::shared_ptr<const std::vector<u8>> asset(const std::string& normalized_path) {
    if (g_arena_count == 0) return nullptr;
    std::lock_guard lk(g_mu);

    if (normalized_path == "published/data/level_index.sb") {
        if (!g_patched_level_index && !g_ipad_level_index_path.empty()) {
            const auto raw = read_host_file(g_ipad_level_index_path);
            std::vector<u8> patched;
            int count = 0;
            if (survival_core::patch_level_index_for_survival(raw, patched, &count)) {
                g_patched_level_index = std::make_shared<const std::vector<u8>>(std::move(patched));
                LOGI("[survival] merged %d Survival arena entries into level_index.sb", count);
            } else {
                LOGW("[survival] failed to patch iPad level_index.sb; falling back to Android level_index.sb");
            }
        }
        return g_patched_level_index;
    }

    constexpr std::string_view kMapsPrefix = "published/maps/";
    if (normalized_path.starts_with(kMapsPrefix)) {
        const std::string_view fname = std::string_view(normalized_path).substr(kMapsPrefix.size());
        const auto* arena = survival_core::find_arena_by_map(fname);
        if (arena && g_arena_present[std::size_t(arena->number - 1)]) {
            auto it = g_map_cache.find(normalized_path);
            if (it != g_map_cache.end()) return it->second;
            const std::string full =
                host_file::utf8(host_file::path(g_ios_assets_dir) / "published" / "maps" / arena->map_file);
            auto bytes = read_host_file(full);
            if (!bytes.empty()) {
                auto ptr = std::make_shared<const std::vector<u8>>(std::move(bytes));
                g_map_cache[normalized_path] = ptr;
                return ptr;
            }
        }
    }
    return nullptr;
}

void append_map_listings(std::vector<std::string>& filenames) {
    if (g_arena_count == 0) return;
    for (std::size_t i = 0; i < survival_core::kArenas.size(); ++i) {
        if (!g_arena_present[i]) continue;
        const std::string f = survival_core::kArenas[i].map_file;
        if (std::find(filenames.begin(), filenames.end(), f) == filenames.end()) {
            filenames.push_back(f);
        }
    }
}

void on_level_load(const std::string& level_id) {
    const auto* arena = survival_core::find_arena_by_id(level_id);
    if (!arena || !arena_available(arena->number)) {
        if (g_active.exchange(false, std::memory_order_relaxed)) {
            std::lock_guard lk(g_mu);
            save_personal_bests_locked();
            g_active_arena_num = 0;
            g_zones_bound = false;
            g_gear_granted = false;
            g_gameplay_started = false;
            g_pending_heal_frac = 0.0f;
            g_bound_world = 0;
            g_zone_addrs.clear();
            g_counted_deaths.clear();
            LOGI("[survival] exited Survival Mode");
        }
        g_pending_survival.store(false, std::memory_order_relaxed);
        return;
    }

    auto map_bytes = asset(std::string("published/maps/") + arena->map_file);
    survival_core::ScenePlan plan;
    if (!map_bytes || !survival_core::parse_survival_scene(*map_bytes, plan)) {
        LOGW("[survival] failed to parse DSSurvivalComponent wave plan from %s", arena->map_file);
        g_active.store(false, std::memory_order_relaxed);
        g_pending_survival.store(false, std::memory_order_relaxed);
        return;
    }

    std::lock_guard lk(g_mu);
    g_active_arena_num = arena->number;
    g_sched.reset(plan);
    g_zones_bound = false;
    g_gear_granted = false;
    g_gameplay_started = false;
    g_best_updated = false;
    g_new_best_time = false;
    g_new_best_score = false;
    g_pending_heal_frac = 0.0f;
    g_last_ticks = SDL_GetTicks();
    g_rng.seed(g_last_ticks ^ u32(arena->number * kArenaSeedSalt));
    g_bound_world = 0;
    g_zone_addrs.clear();
    g_counted_deaths.clear();
    g_picker_open.store(false, std::memory_order_relaxed);
    g_active.store(true, std::memory_order_relaxed);
    g_pending_survival.store(false, std::memory_order_relaxed);
    LOGI("[survival] started arena %d: %s (%zu waves, %zu spawn zones)", arena->number, arena->title,
         plan.waves.size(), plan.zones.size());
}

bool launch_arena(int n) {
    if (!arena_available(n)) return false;
    std::lock_guard lk(g_mu);
    g_pending_launch_arena = n;
    g_pending_retry = false;
    g_picker_open.store(false, std::memory_order_relaxed);
    g_pending_survival.store(true, std::memory_order_relaxed);
    return true;
}

void game_frame(u32 world, u32 player) {
    // Handle deferred arena launches or retries on the main/game thread.
    int to_launch = 0;
    {
        std::lock_guard lk(g_mu);
        if (g_pending_launch_arena > 0) {
            to_launch = g_pending_launch_arena;
            g_pending_launch_arena = 0;
        } else if (g_pending_retry && g_active_arena_num > 0) {
            to_launch = g_active_arena_num;
            g_pending_retry = false;
        }
    }
    if (to_launch > 0) {
        trigger_level_load_now(to_launch);
        return;
    }

    if (!g_active.load(std::memory_order_relaxed) || !world || !player) return;

    const u32 now = SDL_GetTicks();
    int dt_ms = 0;
    bool need_gear = false;
    {
        std::lock_guard lk(g_mu);
        if (g_last_ticks != 0 && now >= g_last_ticks) dt_ms = int(now - g_last_ticks);
        g_last_ticks = now;
        if (!g_zones_bound || g_bound_world != world) {
            bind_spawn_zones_locked(world);
        }
        if (!g_gear_granted && fn_give_weapons) {
            g_gear_granted = true;
            need_gear = true;
        }
    }
    if (need_gear) {
        cpu::call(fn_give_weapons, {player});
        LOGI("[survival] granted full Survival weapon loadout");
    }

    // Do not advance survival timers or spawn enemies while paused/menus/picker are open.
    if (!input::controls_active() || g_picker_open.load(std::memory_order_relaxed)) return;

    float pending_heal = 0.0f;
    {
        std::lock_guard lk(g_mu);
        g_gameplay_started = true;
        pending_heal = g_pending_heal_frac;
        g_pending_heal_frac = 0.0f;
    }

    // Apply deferred combo-kill health bonus safely on the game thread.
    if (pending_heal > 0.0f && fn_player_get_health_max && fn_player_set_health &&
        mem::range_mapped(player + kPlayerHealthOffset, 4)) {
        const u32 cur_bits = mem::r32(player + kPlayerHealthOffset);
        float cur_hp = 0.0f;
        std::memcpy(&cur_hp, &cur_bits, 4);
        const u32 max_bits = cpu::call(fn_player_get_health_max, {player});
        float max_hp = 0.0f;
        std::memcpy(&max_hp, &max_bits, 4);
        if (std::isfinite(cur_hp) && std::isfinite(max_hp) && cur_hp > 0.0f && max_hp > 0.0f && cur_hp < max_hp) {
            const float next_hp = std::min(max_hp, cur_hp + max_hp * pending_heal);
            u32 next_bits = 0;
            std::memcpy(&next_bits, &next_hp, 4);
            cpu::call(fn_player_set_health, {player, next_bits, 0});
        }
    }

    // Query live native enemy counts and EA's Survival Tweaks caps.
    const int alive_enemies = fn_world_keep_alive ? int(cpu::call(fn_world_keep_alive, {world})) : 0;
    const bool brute_alive =
        fn_world_obj_alive ? (int(cpu::call(fn_world_obj_alive, {world, static_cast<u32>(GameObjectType::Brute)})) > 0)
                           : false;
    int max_normal = survival_core::Scheduler::kDefaultMaxEnemies;
    int max_with_brute = survival_core::Scheduler::kDefaultMaxWithBrute;
    if (fn_tweaks_get) {
        const u32 tw = cpu::call(fn_tweaks_get);
        if (tw >= kMinValidGuestPtr && mem::range_mapped(tw + kTweaksMaxEnemiesOffset, 8)) {
            const int mn = int(mem::r32(tw + kTweaksMaxEnemiesOffset));
            const int mb = int(mem::r32(tw + kTweaksMaxWithBruteOffset));
            if (mn >= kMinTweaksMaxEnemies && mn <= kMaxTweaksMaxEnemies) max_normal = mn;
            if (mb >= kMinTweaksMaxWithBrute && mb <= kMaxTweaksMaxWithBrute) max_with_brute = mb;
        }
    }

    std::vector<std::size_t> due_waves;
    {
        std::lock_guard lk(g_mu);
        g_sched.tick(dt_ms, alive_enemies, brute_alive, max_normal, max_with_brute, due_waves);
    }
    if (due_waves.empty() || !fn_spawnzone_spawn) return;
    const bool allow = !fn_player_allow_spawns || (cpu::call(fn_player_allow_spawns, {player}) & 0xffu) != 0;
    if (!allow) {
        static bool logged_block = false;
        if (!logged_block) {
            logged_block = true;
            LOGI("[survival] spawn waiting: player->allowSpawns()==0 (alive=%d)", alive_enemies);
        }
        return;
    }

    const objs::Vec3 ppos = objs::pos(player);
    struct CandidateZone {
        u32 addr = 0;
        float rmin = 0.0f;
        float rmax = kDefaultMaxSpawnRange;
        std::string actor_name;
        std::string spawn_type;
    };
    for (const std::size_t wi : due_waves) {
        std::vector<CandidateZone> cands;
        {
            std::lock_guard lk(g_mu);
            const auto& plan = g_sched.plan();
            if (wi >= plan.waves.size()) continue;
            const auto& w = plan.waves[wi];
            const std::size_t zcount = w.zone_indices.size();
            if (zcount == 0) continue;
            const std::size_t start_cur = g_sched.zone_cursor(wi);
            cands.reserve(zcount);
            for (std::size_t k = 0; k < zcount; ++k) {
                const std::size_t zi = w.zone_indices[(start_cur + k) % zcount];
                if (zi >= g_zone_addrs.size()) continue;
                const u32 addr = g_zone_addrs[zi];
                if (addr < kMinValidGuestPtr || !mem::range_mapped(addr + kSpawnZoneSurvivalFlagOffset, 1)) continue;
                const auto& zs = plan.zones[zi];
                cands.push_back({addr, zs.range_min, zs.range_max > 0.0f ? zs.range_max : kDefaultMaxSpawnRange,
                                 zs.actor_name, zs.spawn_type});
            }
        }

        // Match original iPad ScriptSurvival::DoSpawn(): pick a random idle zone within
        // [FromPlayerRangeMin, FromPlayerRangeMax] (falling back to a random idle zone >= kFallbackMinSpawnDistance).
        std::vector<std::pair<const CandidateZone*, float>> in_range;
        std::vector<std::pair<const CandidateZone*, float>> far_fallback;
        std::vector<std::pair<const CandidateZone*, float>> any_fallback;
        for (const auto& c : cands) {
            const u32 state = mem::r32(c.addr + kSpawnZoneStateOffset);
            const u32 cur_enemy = mem::r32(c.addr + kSpawnZoneCurrentEnemyOffset);
            const bool is_idle = (state == static_cast<u32>(SpawnZoneState::Idle) ||
                                  state == static_cast<u32>(SpawnZoneState::Finished));
            if (!is_idle || cur_enemy != 0) continue;  // currently busy spawning

            const objs::Vec3 zpos = objs::pos(c.addr);
            const float dx = zpos.x - ppos.x, dy = zpos.y - ppos.y, dz = zpos.z - ppos.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist >= c.rmin && dist <= c.rmax) {
                in_range.push_back({&c, dist});
            } else if (dist >= kFallbackMinSpawnDistance) {
                far_fallback.push_back({&c, dist});
            } else {
                any_fallback.push_back({&c, dist});
            }
        }
        const CandidateZone* chosen = nullptr;
        float chosen_dist = 0.0f;
        const auto& pool = !in_range.empty() ? in_range : (!far_fallback.empty() ? far_fallback : any_fallback);
        if (!pool.empty()) {
            const std::size_t pick = std::uniform_int_distribution<std::size_t>(0, pool.size() - 1)(g_rng);
            chosen = pool[pick].first;
            chosen_dist = pool[pick].second;
        }
        if (chosen) {
            // Re-assert idle + reusable flags before spawning so the zone always resets cleanly.
            mem::w32(chosen->addr + kSpawnZoneStateOffset, static_cast<u32>(SpawnZoneState::Idle));
            mem::w8(chosen->addr + kSpawnZoneReusableOffset, 1);
            mem::w8(chosen->addr + kSpawnZoneSurvivalFlagOffset, 1);
            cpu::call(fn_spawnzone_spawn, {chosen->addr});
            int total_spawns = 0;
            {
                std::lock_guard lk(g_mu);
                g_sched.on_wave_spawned(wi);
                total_spawns = g_sched.total_spawns();
            }
            const int alive_after = fn_world_keep_alive ? int(cpu::call(fn_world_keep_alive, {world})) : -1;
            if (total_spawns <= 5) {
                LOGI("[survival] spawn #%d wave=%zu zone=%s type=%s dist=%.1fm alive=%d->%d", total_spawns, wi + 1,
                     chosen->actor_name.c_str(), chosen->spawn_type.c_str(), chosen_dist, alive_enemies, alive_after);
            } else {
                LOGD("[survival] spawn #%d wave=%zu zone=%s type=%s dist=%.1fm alive=%d->%d", total_spawns, wi + 1,
                     chosen->actor_name.c_str(), chosen->spawn_type.c_str(), chosen_dist, alive_enemies, alive_after);
            }
            break;  // one spawn per global stagger window; busy waves fall through to later entries in due_waves
        }
    }
}

bool event(const SDL_Event& e) {
    if (!available()) return false;

    // F4 toggles the Survival Arena Picker overlay from anywhere (main menu or in-game).
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F4) {
        const bool next = !g_picker_open.load(std::memory_order_relaxed);
        g_picker_open.store(next, std::memory_order_relaxed);
        if (next) {
            for (int i = 0; i < 4; ++i) {
                if (g_arena_present[std::size_t(i)]) {
                    g_picker_cursor = i;
                    break;
                }
            }
        }
        return true;
    }

    // Handle Game Over instant Retry hotkey (R) while dead in Survival Mode.
    if (g_active.load(std::memory_order_relaxed) && !g_picker_open.load(std::memory_order_relaxed)) {
        bool dead = false;
        {
            std::lock_guard lk(g_mu);
            dead = g_sched.is_dead();
        }
        if (dead && e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_R) {
            std::lock_guard lk(g_mu);
            g_pending_retry = true;
            return true;
        }
    }

    if (!g_picker_open.load(std::memory_order_relaxed)) return false;

    auto move_cursor = [](int delta) {
        for (int tries = 0; tries < 4; ++tries) {
            g_picker_cursor = (g_picker_cursor + delta + 4) % 4;
            if (g_arena_present[std::size_t(g_picker_cursor)]) break;
        }
    };

    if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        switch (e.key.keysym.scancode) {
        case SDL_SCANCODE_ESCAPE:
            g_picker_open.store(false, std::memory_order_relaxed);
            return true;
        case SDL_SCANCODE_UP:
        case SDL_SCANCODE_W:
            move_cursor(-1);
            return true;
        case SDL_SCANCODE_DOWN:
        case SDL_SCANCODE_S:
            move_cursor(1);
            return true;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_SPACE:
            launch_arena(g_picker_cursor + 1);
            return true;
        case SDL_SCANCODE_1: launch_arena(1); return true;
        case SDL_SCANCODE_2: launch_arena(2); return true;
        case SDL_SCANCODE_3: launch_arena(3); return true;
        case SDL_SCANCODE_4: launch_arena(4); return true;
        default: return true;
        }
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN) {
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_B:
            g_picker_open.store(false, std::memory_order_relaxed);
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
            move_cursor(-1);
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
            move_cursor(1);
            return true;
        case SDL_CONTROLLER_BUTTON_A:
            launch_arena(g_picker_cursor + 1);
            return true;
        default: return true;
        }
    }
    return false;
}

bool click(float gx, float gy) {
    if (!g_picker_open.load(std::memory_order_relaxed)) return false;
    const PickerLayout l = compute_picker_layout(float(g_config.screen_w), float(g_config.screen_h));
    if (gx < l.bx || gx > l.bx + l.box_w || gy < l.by || gy > l.by + l.box_h) {
        g_picker_open.store(false, std::memory_order_relaxed);
        return true;
    }
    for (int i = 0; i < 4; ++i) {
        const float ry = l.row0_y + i * l.row_h;
        if (gy >= ry && gy < ry + l.row_h && g_arena_present[std::size_t(i)]) {
            g_picker_cursor = i;
            launch_arena(i + 1);
            return true;
        }
    }
    return true;
}

void draw(int screen_w, int screen_h) {
    if (!available()) return;
    const float sw = float(screen_w), sh = float(screen_h);

    // 1. Active Survival HUD bar + Wave Banner + Game Over Summary.
    if (g_active.load(std::memory_order_relaxed)) {
        int arena_num = 0, kills = 0, score = 0, combo = 0, wave = 0, total_waves = 0;
        u64 elapsed_ms = 0;
        bool started = false, dead = false, nb_time = false, nb_score = false;
        std::string banner;
        {
            std::lock_guard lk(g_mu);
            started = g_gameplay_started;
            arena_num = g_active_arena_num;
            kills = g_sched.kills();
            score = g_sched.score();
            combo = g_sched.combo();
            wave = g_sched.current_wave();
            total_waves = g_sched.total_waves();
            elapsed_ms = g_sched.elapsed_ms();
            dead = g_sched.is_dead();
            nb_time = g_new_best_time;
            nb_score = g_new_best_score;
            banner = g_sched.banner_text();
        }
        if (started || dead) {
        const auto* arena = survival_core::find_arena_by_number(arena_num);
        const char* title = arena ? arena->title : "SURVIVAL";
        const float px = std::max(1.5f, sh / 300.0f);
        char tier_str[24];
        if (total_waves > 0 && wave >= total_waves) {
            std::snprintf(tier_str, sizeof tier_str, "MAX");
        } else {
            std::snprintf(tier_str, sizeof tier_str, "TIER %d", wave);
        }
        char hud[160];
        if (combo > 1) {
            std::snprintf(hud, sizeof hud, "%s  |  %s  |  %s  |  KILLS %d (x%d)  |  SCORE %d", title,
                          survival_core::format_time(elapsed_ms).c_str(), tier_str, kills, combo, score);
        } else {
            std::snprintf(hud, sizeof hud, "%s  |  %s  |  %s  |  KILLS %d  |  SCORE %d", title,
                          survival_core::format_time(elapsed_ms).c_str(), tier_str, kills, score);
        }
        const float tw = hle::overlay_text(-10000, -10000, px, hud, 0);
        const float hx = (sw - tw) * 0.5f;
        const float hy = 10.0f * px;
        hle::overlay_rect(hx - 4 * px, hy - 3 * px, tw + 8 * px, 13 * px, 0x061018c8u);
        hle::overlay_text(hx, hy, px, hud, 0x70e8ffffu);

        if (!banner.empty() && !dead) {
            const float bpx = px * 1.25f;
            const float bw = hle::overlay_text(-10000, -10000, bpx, banner.c_str(), 0);
            const float bx = (sw - bw) * 0.5f;
            const float by = hy + 16.0f * px;
            hle::overlay_rect(bx - 4 * bpx, by - 2 * bpx, bw + 8 * bpx, 11 * bpx, 0x180808c8u);
            hle::overlay_text(bx, by, bpx, banner.c_str(), 0xffb060ffu);
        }

        if (dead) {
            const float gpx = std::max(1.8f, sh / 280.0f);
            const char* hdr = "SURVIVAL OVER";
            const char* hint = "[R] RETRY ARENA   [F4] PICK ARENA";
            char line1[96], line2[96];
            std::snprintf(line1, sizeof line1, "TIME: %s%s   KILLS: %d",
                          survival_core::format_time(elapsed_ms).c_str(), nb_time ? " (NEW BEST!)" : "", kills);
            std::snprintf(line2, sizeof line2, "SCORE: %d%s   %s", score, nb_score ? " (NEW BEST!)" : "",
                          tier_str);
            const float hw = hle::overlay_text(-10000, -10000, gpx * 1.4f, hdr, 0);
            const float w1 = hle::overlay_text(-10000, -10000, gpx, line1, 0);
            const float w2 = hle::overlay_text(-10000, -10000, gpx, line2, 0);
            const float wh = hle::overlay_text(-10000, -10000, gpx * 0.9f, hint, 0);
            const float gw = std::min(sw - 12.0f * gpx, std::max({hw, w1, w2, wh}) + 22.0f * gpx);
            const float gh = 78.0f * gpx;
            const float gx = (sw - gw) * 0.5f, gy = sh * 0.24f;
            hle::overlay_rect(gx, gy, gw, gh, 0x080c12e0u);
            hle::overlay_text(gx + (gw - hw) * 0.5f, gy + 8 * gpx, gpx * 1.4f, hdr, 0xff5040ffu);
            hle::overlay_text(gx + 10 * gpx, gy + 28 * gpx, gpx, line1, 0xe8f4ffffu);
            hle::overlay_text(gx + 10 * gpx, gy + 42 * gpx, gpx, line2, 0xe8f4ffffu);
            hle::overlay_text(gx + (gw - wh) * 0.5f, gy + 60 * gpx, gpx * 0.9f, hint, 0x70e8ffffu);
        }
        }
    }

    // 2. F4 Survival Arena Picker overlay.
    if (!g_picker_open.load(std::memory_order_relaxed)) return;
    const PickerLayout l = compute_picker_layout(sw, sh);
    hle::overlay_rect(l.bx, l.by, l.box_w, l.box_h, 0x060e16e8u);
    hle::overlay_text(l.bx + 9 * l.px, l.by + 7 * l.px, l.px * 1.15f, l.header, 0x70e8ffffu);

    for (int i = 0; i < 4; ++i) {
        const float ry = l.row0_y + i * l.row_h;
        const bool sel = (i == g_picker_cursor);
        const bool ok = g_arena_present[std::size_t(i)];
        if (sel) hle::overlay_rect(l.bx + 5 * l.px, ry - 2 * l.px, l.box_w - 10 * l.px, l.row_h - 2 * l.px, 0x1a4a68d8u);
        const std::string line = format_picker_row(i);
        hle::overlay_text(l.bx + 10 * l.px, ry + 2 * l.px, l.px, line.c_str(),
                          !ok ? 0x667078ffu : (sel ? 0xffffffffu : 0x9ad8f0ffu));
    }

    hle::overlay_text(l.bx + 9 * l.px, l.by + l.box_h - 12 * l.px, l.px * 0.8f, l.footer, 0x80b0c8ffu);
}

std::string status_summary() {
    if (!available()) return "survival mode unavailable: import an iPad IPA with --ipa first";
    std::string out = "Survival arenas (use /survival_1 .. /survival_4 or press F4):";
    for (int i = 0; i < 4; ++i) {
        const auto& a = survival_core::kArenas[std::size_t(i)];
        if (!g_arena_present[std::size_t(i)]) continue;
        out += " [" + std::to_string(a.number) + "] " + a.title;
        const int bt = get_best_time_sec(a.number);
        const int bs = get_best_score(a.number);
        if (bt > 0 || bs > 0) {
            out += " (best " + survival_core::format_time(u64(bt) * 1000u) + " / " + std::to_string(bs) + ")";
        }
    }
    return out;
}

}  // namespace survival
