// Synthetic unit tests for Survival Mode core parsers, wave scheduler, scoring, and save guards.
// No game assets, saves, or extracted bytes are used.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "level_index.h"
#include "sbin.h"
#include "survival_mode_core.h"
#include "survival_sounds.h"

namespace {

using Bytes = std::vector<uint8_t>;

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

template <class T>
void append(Bytes& b, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(T));
}

template <class T>
void put(Bytes& b, size_t off, T v) {
    std::memcpy(b.data() + off, &v, sizeof(T));
}

template <class T>
T get(const uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

void add_chunk(Bytes& file, const char* tag, const Bytes& body) {
    file.insert(file.end(), tag, tag + 4);
    append(file, uint32_t(body.size()));
    append(file, uint32_t(0));
    file.insert(file.end(), body.begin(), body.end());
    while (file.size() % 4) file.push_back(0);
}

struct FieldDef {
    const char* name;
    uint16_t type;
    uint16_t offset;
};

sbin::Database build_empty_db(const std::vector<std::pair<const char*, std::vector<FieldDef>>>& schema) {
    std::vector<std::string> strings;
    auto intern = [&](const std::string& s) {
        strings.push_back(s);
        return uint16_t(strings.size());
    };
    Bytes structures, fields;
    uint16_t field_count = 0;
    for (const auto& [sname, members] : schema) {
        append(structures, intern(sname));
        append(structures, field_count);
        append(structures, uint16_t(members.size()));
        for (const auto& f : members) {
            append(fields, intern(f.name));
            append(fields, f.type);
            append(fields, f.offset);
            append(fields, uint16_t(0));
            ++field_count;
        }
    }
    Bytes strs;
    append(strs, uint32_t(strings.size()));
    for (const auto& s : strings) {
        append(strs, uint32_t(s.size()));
        strs.insert(strs.end(), s.begin(), s.end());
    }
    Bytes headers, data;
    append(headers, uint32_t(2));  // synthetic root array
    append(data, uint16_t(5));
    append(data, uint16_t(0));
    append(data, uint32_t(0));

    Bytes file{'S', 'B', 'I', 'N'};
    append(file, uint32_t(2));
    add_chunk(file, "STRU", structures);
    add_chunk(file, "FIEL", fields);
    add_chunk(file, "STRS", strs);
    add_chunk(file, "OHDR", headers);
    add_chunk(file, "DATA", data);

    sbin::Database db;
    require(db.parse(file), "synthetic SBIN schema must parse");
    return db;
}

void test_arena_metadata_and_helpers() {
    require(survival_core::find_arena_by_number(0) == nullptr, "arena 0 invalid");
    require(survival_core::find_arena_by_number(5) == nullptr, "arena 5 invalid");
    const auto* a1 = survival_core::find_arena_by_number(1);
    const auto* a4 = survival_core::find_arena_by_number(4);
    require(a1 && std::string(a1->level_id) == "survival_01", "arena 1 id");
    require(a4 && std::string(a4->map_file) == "04_survival.scene.sb", "arena 4 map");
    require(survival_core::find_arena_by_id("survival_02")->number == 2, "lookup by id");
    require(survival_core::find_arena_by_id("01_gov_01") == nullptr, "story level is not survival");
    require(survival_core::find_arena_by_map("03_survival.scene.sb")->number == 3, "lookup by map");

    require(survival_core::is_campaign_save_filename("/data/var/Profile0_LevelSave.sb"), "LevelSave guarded");
    require(survival_core::is_campaign_save_filename("profile1_checkpointsave.sb"), "CheckpointSave guarded (case-insensitive)");
    require(!survival_core::is_campaign_save_filename("settings.sb"), "settings.sb not treated as campaign slot");
    require(!survival_core::is_campaign_save_filename("AchievementsSave.sb"), "AchievementsSave allowed");

    require(survival_core::format_time(0) == "00:00", "format 0ms");
    require(survival_core::format_time(65000) == "01:05", "format 65s");
    require(survival_core::format_time(600000) == "10:00", "format 10m");
}

void test_best_results_per_slot() {
    using survival_core::best_key;
    require(best_key("best_score", 2, false) == "endless_best_score_02", "key of an Endless best");
    std::set<std::string> keys;
    for (int arena = 1; arena <= 4; ++arena)
        for (bool timed : {false, true}) keys.insert(best_key("best_score", arena, timed));
    require(keys.size() == 8, "every arena and mode has a best of its own");
    require(survival_core::slot_for_bests(2) == 2 && survival_core::slot_for_bests(-1) == 0 && survival_core::slot_for_bests(3) == 0,
            "a run without a slot counts for the first");
}

void test_patch_level_index() {
    sbin::Database db = build_empty_db({
        {"Level", {{"Id", 13, 0}, {"Type", 13, 2}, {"Map", 13, 4}}},
    });
    const int s_level = db.find_struct("Level");
    const int stride = db.struct_size(s_level);
    require(stride >= 6, "Level struct size");

    Bytes rows;
    auto push_level = [&](const char* id, const char* type, const char* map) {
        Bytes r(size_t(stride), 0);
        put(r, 0, db.add_string(id));
        put(r, 2, db.add_string(type));
        put(r, 4, db.add_string(map));
        rows.insert(rows.end(), r.begin(), r.end());
    };
    push_level("01_gov_01", "map", "01_gov_01");
    push_level("survival_01", "survival", "01_survival");
    push_level("survival_02", "survival", "02_survival");
    db.add_array(16, uint16_t(s_level), 3, rows);

    const Bytes raw = db.serialize();
    Bytes patched;
    int count = 0;
    require(survival_core::patch_level_index_for_survival(raw, patched, &count), "patch_level_index succeeds");
    require(count == 2, "patched exactly 2 survival entries");

    sbin::Database verify;
    require(verify.parse(patched), "patched SBIN parses back cleanly");
    const int vs_level = verify.find_struct("Level");
    const int o_id = verify.field_offset(vs_level, "Id");
    const int o_type = verify.field_offset(vs_level, "Type");
    int map_count = 0;
    int surv_count = 0;
    for (size_t i = 0; i < verify.object_count(); ++i) {
        if (verify.kind(i) != 2 || verify.array_elem_type(i) != 16 || int(verify.array_struct(i)) != vs_level) continue;
        const uint8_t* base = verify.body(i);
        const uint32_t st = verify.array_stride(i);
        for (uint32_t k = 0; k < verify.array_count(i); ++k) {
            const uint8_t* rec = base + k * st;
            const std::string t = verify.string(get<uint16_t>(rec + o_type));
            const std::string id = verify.string(get<uint16_t>(rec + o_id));
            require(!id.empty(), "level id preserved");
            if (t == "map") ++map_count;
            if (t == "survival") ++surv_count;
        }
    }
    require(map_count == 3 && surv_count == 0, "all survival entries rewritten to map without touching story entries");

    // Patching an already-patched file (zero "survival" entries) returns false cleanly.
    Bytes patched_again;
    int count2 = 0;
    require(!survival_core::patch_level_index_for_survival(patched, patched_again, &count2) && count2 == 0,
            "second patch reports zero changes");
}

void test_level_ids() {
    sbin::Database db = build_empty_db({
        {"Level", {{"LevelId", 13, 0}, {"Map", 13, 2}}},
        {"Chapter", {{"LevelId", 13, 0}}},
    });
    const int level = db.find_struct("Level"), chapter = db.find_struct("Chapter");
    const auto rows = [&](int type, const std::vector<std::string>& ids) {
        Bytes out;
        for (const std::string& id : ids) {
            Bytes row(size_t(db.struct_size(type)), 0);
            put(row, 0, id.empty() ? uint16_t(0) : db.add_string(id));
            out.insert(out.end(), row.begin(), row.end());
        }
        return out;
    };
    db.add_array(16, uint16_t(level), 3, rows(level, {"01_gov_01", "", "my_corridor"}));
    db.add_array(16, uint16_t(chapter), 1, rows(chapter, {"only_in_a_chapter"}));
    require(level_index::level_ids(db.serialize()) == std::vector<std::string>{"01_gov_01", "my_corridor"},
            "the ids of the level records, and nothing else");
    require(level_index::level_ids({}).empty(), "a missing list has no levels");
    require(level_index::level_ids(Bytes(64, 0x5a)).empty(), "nor has an unreadable one");
    require(level_index::level_ids(build_empty_db({{"Other", {{"LevelId", 13, 0}}}}).serialize()).empty(),
            "nor has a file without level records");
}

void test_parse_survival_scene() {
    sbin::Database db = build_empty_db({
        {"actor", {{"name", 13, 0}, {"components", 17, 4}}},
        {"DSSurvivalComponent",
         {{"ActivateDelay", 4, 0}, {"InitialSpawnDelay", 4, 4}, {"SpawnTimeDecay", 4, 8}, {"MinSpawnTime", 4, 12},
          {"SpawnerName", 13, 16}}},
        {"DSSpawnComponent",
         {{"SpawnType", 13, 0}, {"FromPlayerRangeMin", 10, 4}, {"FromPlayerRangeMax", 10, 8}, {"WaveName", 13, 12},
          {"Priority", 4, 16}}},
        {"DSTeamComponent", {{"Name", 13, 0}}},
    });
    const uint16_t s_actor = uint16_t(db.find_struct("actor"));
    const uint16_t s_surv = uint16_t(db.find_struct("DSSurvivalComponent"));
    const uint16_t s_spawn = uint16_t(db.find_struct("DSSpawnComponent"));
    const uint16_t s_team = uint16_t(db.find_struct("DSTeamComponent"));

    auto add_actor = [&](const char* name, const std::vector<int32_t>& comp_refs) {
        Bytes arr;
        for (int32_t r : comp_refs) append(arr, r);
        const int32_t arr_idx = int32_t(db.add_array(15, 0, uint32_t(comp_refs.size()), arr));
        Bytes a(size_t(db.struct_size(s_actor)), 0);
        put(a, 0, db.add_string(name));
        put(a, 4, arr_idx);
        db.add_struct_object(s_actor, a);
    };
    auto add_team = [&](const char* team) {
        Bytes t(size_t(db.struct_size(s_team)), 0);
        put(t, 0, db.add_string(team));
        return int32_t(db.add_struct_object(s_team, t));
    };
    auto add_surv = [&](int32_t act, int32_t init, int32_t decay, int32_t mn, const char* label) {
        Bytes s(size_t(db.struct_size(s_surv)), 0);
        put(s, 0, act);
        put(s, 4, init);
        put(s, 8, decay);
        put(s, 12, mn);
        put(s, 16, db.add_string(label));
        return int32_t(db.add_struct_object(s_surv, s));
    };
    auto add_spawn = [&](const char* type, float rmin, float rmax, const char* wave_name, int32_t prio) {
        Bytes sp(size_t(db.struct_size(s_spawn)), 0);
        put(sp, 0, db.add_string(type));
        put(sp, 4, rmin);
        put(sp, 8, rmax);
        put(sp, 12, db.add_string(wave_name));
        put(sp, 16, prio);
        return int32_t(db.add_struct_object(s_spawn, sp));
    };

    // Wave 2 added first out-of-order to verify ActivateDelay sorting; linked via WaveName fallback (no team).
    add_actor("surv_wave_brutes", {add_surv(120000, 15000, 1000, 5000, "brutes")});
    // Wave 1 linked via DSTeamComponent "S01".
    add_actor("surv_wave_slashers", {add_team("S01"), add_surv(2000, 4000, 500, 1500, "slashers")});

    add_actor("zone_s1_a", {add_team("S01"), add_spawn("slasher", 4.0f, 30.0f, "", 1)});
    add_actor("zone_s1_b", {add_team("S01"), add_spawn("slasher", 2.0f, 25.0f, "", 1)});
    add_actor("zone_b1", {add_spawn("brute", 6.0f, 40.0f, "surv_wave_brutes", 1)});

    survival_core::ScenePlan plan;
    require(survival_core::parse_survival_scene(db.serialize(), plan), "parse_survival_scene succeeds");
    require(plan.waves.size() == 2, "2 waves parsed");
    require(plan.zones.size() == 3, "3 spawn zones parsed");
    require(plan.waves[0].actor_name == "surv_wave_slashers" && plan.waves[0].activate_delay_ms == 2000,
            "waves sorted ascending by ActivateDelay");
    require(plan.waves[0].zone_indices.size() == 2, "wave 1 linked to 2 zones via DSTeamComponent");
    require(plan.waves[1].actor_name == "surv_wave_brutes" && plan.waves[1].zone_indices.size() == 1,
            "wave 2 linked to 1 zone via WaveName fallback");
}

void test_scheduler_waves_caps_and_scoring() {
    survival_core::ScenePlan plan;
    plan.zones.push_back({"z0", "S01", "", "slasher", 0.0f, 50.0f, 1});
    plan.zones.push_back({"z1", "S01", "", "slasher", 0.0f, 50.0f, 1});
    plan.zones.push_back({"z2", "S02", "", "brute", 0.0f, 50.0f, 1});

    survival_core::WaveSpec w1;
    w1.actor_name = "w1";
    w1.team_name = "S01";
    w1.spawner_label = "slashers";
    w1.activate_delay_ms = 2000;
    w1.initial_spawn_delay_ms = 3000;
    w1.spawn_time_decay_ms = 1000;
    w1.min_spawn_time_ms = 1500;
    w1.zone_indices = {0, 1};

    survival_core::WaveSpec w2;
    w2.actor_name = "w2";
    w2.team_name = "S02";
    w2.spawner_label = "brutes";
    w2.activate_delay_ms = 5000;
    w2.initial_spawn_delay_ms = 10000;
    w2.spawn_time_decay_ms = 500;
    w2.min_spawn_time_ms = 2000;
    w2.zone_indices = {2};

    plan.waves = {w1, w2};

    survival_core::Scheduler sched;
    sched.reset(plan);
    std::vector<size_t> due;

    // Advance 1800ms in 200ms steps: wave 1 not yet unlocked.
    for (int i = 0; i < 9; ++i) {
        sched.tick(200, 0, false, 6, 3, due);
        require(due.empty(), "no wave due before ActivateDelay");
    }
    require(sched.current_wave() == 0, "still wave 0 before unlock");

    // Cross 2000ms: wave 1 unlocks and immediately requests a spawn!
    sched.tick(200, 0, false, 6, 3, due);
    require(sched.current_wave() == 1, "wave 1 unlocked");
    require(sched.banner_text() == "WAVE 1 - SLASHERS", "wave 1 banner uses WAVE label");
    require(due.size() == 1 && due[0] == 0, "wave 1 due immediately on unlock");
    require(sched.zone_cursor(0) == 0, "zone cursor starts at 0");
    sched.on_wave_spawned(0);
    require(sched.zone_cursor(0) == 1, "zone cursor advances round-robin");

    // Next cooldown should be 3000ms (initial_spawn_delay_ms), then next spawn decays to 2000ms, then clamps at 1500ms.
    for (int i = 0; i < 14; ++i) {  // 2800ms total
        sched.tick(200, 1, false, 6, 3, due);
        require(due.empty(), "wave 1 cooling down");
    }
    // Cross 5000ms (t=5000): wave 2 unlocks and takes priority first, while wave 1 is also listed as fallback.
    sched.tick(200, 1, false, 6, 3, due);
    require(sched.current_wave() == 2, "wave 2 unlocked at 5000ms");
    require(due.size() == 2 && due[0] == 1 && due[1] == 0, "newer wave 2 prioritized first with wave 1 fallback");
    sched.on_wave_spawned(1);

    // Brute cap test: with brute_alive=true and alive=3, cap is 3 -> no spawn even after stagger expires.
    for (int i = 0; i < 10; ++i) sched.tick(200, 3, true, 6, 3, due);
    require(due.empty(), "Brute cap halts spawning at 3 alive enemies");

    // Drop alive below brute cap -> wave 1 (already ready) spawns.
    sched.tick(200, 2, true, 6, 3, due);
    require(due.size() == 1 && due[0] == 0, "wave 1 spawns once under cap");
    sched.on_wave_spawned(0);

    // Verify decay: after two spawns (3000 -> 2000 -> 1500), wave 1 should be ready again after 2000ms!
    for (int i = 0; i < 9; ++i) sched.tick(200, 1, false, 6, 3, due);  // 1800ms
    require(due.empty(), "wave 1 cooling for decayed 2000ms");
    sched.tick(200, 1, false, 6, 3, due);  // 2000ms
    require(due.size() == 1 && due[0] == 0, "wave 1 ready after decayed 2000ms delay");
    sched.on_wave_spawned(0);

    // Kills score by enemy type.
    const int time_score = int(sched.elapsed_ms() / 100u);
    sched.record_kill(survival_core::EnemyKind::Slasher);
    require(sched.kills() == 1 && sched.score() == time_score + 150, "Slasher kill = 150 pts");
    sched.record_kill(survival_core::EnemyKind::UberBrute);
    require(sched.kills() == 2 && sched.score() == time_score + 10150, "Uber Brute kill = 10000 pts, no multiplier");

    // Death freezes timer and blocks further kills/spawns.
    const uint64_t t_dead = sched.elapsed_ms();
    sched.mark_dead();
    sched.tick(200, 0, false, 6, 3, due);
    require(sched.elapsed_ms() == t_dead && due.empty(), "dead state freezes clock and stops spawning");
    sched.record_kill(survival_core::EnemyKind::Slasher);
    require(sched.kills() == 2 && sched.record_hit() == 0 && sched.combo() == 0, "kills and hits ignored after death");
}

void test_busy_single_zone_wave10_does_not_starve_earlier_waves() {
    // Regression test: if the highest unlocked wave (e.g. Wave 10 Uber Brute with 1 spawn zone)
    // is ready on its timer while its sole zone is still occupied by a living enemy, tick() must
    // still expose earlier ready waves AND rotate fairly across all unlocked tiers forever.
    survival_core::ScenePlan plan;
    plan.zones.push_back({"z_w1", "S01", "", "slasher", 0.0f, 50.0f, 1});
    plan.zones.push_back({"z_w9", "S09", "", "uberpreggers", 0.0f, 50.0f, 1});
    plan.zones.push_back({"z_w10", "S10", "", "uberbrute", 0.0f, 50.0f, 1});

    survival_core::WaveSpec w1{"w1", "S01", "slashers", 0, 1000, 0, 1000, {0}};
    survival_core::WaveSpec w9{"w9", "S09", "uberpreggers", 1000, 1000, 0, 1000, {1}};
    survival_core::WaveSpec w10{"w10", "S10", "uberbrute", 2000, 1000, 0, 1000, {2}};
    plan.waves = {w1, w9, w10};

    survival_core::Scheduler sched;
    sched.reset(plan);
    std::vector<size_t> due;

    // Advance past Wave 10 unlock (t = 2200ms).
    for (int i = 0; i < 11; ++i) sched.tick(200, 0, false, 6, 3, due);
    require(sched.current_wave() == 3, "final wave unlocked");
    require(due.size() == 3 && due[0] == 2, "newly unlocked final wave tried first, earlier waves included");

    // Simulate Wave 10 spawning its lone Uber Brute -> its single zone is now busy for the next 20 seconds.
    sched.on_wave_spawned(2);

    // Wait 1200ms so Wave 10's cooldown ALSO hits 0 while its zone is still busy.
    for (int i = 0; i < 6; ++i) sched.tick(200, 1, true, 6, 3, due);
    require(due.size() == 3, "all three unlocked waves exposed when ready");
    // Caller skips busy Wave 10 (index 2) and spawns the first idle wave instead.
    bool spawned_non_w10 = false;
    for (size_t wi : due) {
        if (wi != 2) {
            sched.on_wave_spawned(wi);
            spawned_non_w10 = true;
            break;
        }
    }
    require(spawned_non_w10, "busy Wave 10 must not starve earlier waves");

    // After cooldown expires again, rotation must continue serving waves endlessly.
    for (int i = 0; i < 6; ++i) sched.tick(200, 1, true, 6, 3, due);
    require(due.size() >= 2, "waves keep spawning past Wave 10");
}

void test_timed_mode_countdown_and_completion() {
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::Swarm) == 500, "Swarm +0.5s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::Slasher) == 1000, "Slasher +1s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::UberSlasher) == 2000, "UberSlasher +2s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::Lurker) == 2000, "Lurker +2s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::UberLurker) == 4000, "UberLurker +4s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::Pregnant) == 5000, "Pregnant +5s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::UberPregnant) == 10000, "UberPregnant +10s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::Brute) == 90000, "Brute +90s");
    require(survival_core::kill_time_bonus_ms(survival_core::EnemyKind::UberBrute) == 120000, "UberBrute +120s");
    require(survival_core::format_time_bonus(500) == "+0.5s", "format +0.5s");
    require(survival_core::format_time_bonus(5000) == "+5s", "format +5s");

    survival_core::ScenePlan plan;
    plan.zones.push_back({"z1", "S01", "", "slasher", 0.0f, 50.0f, 1});
    plan.waves.push_back({"w1", "S01", "slashers", 0, 1000, 0, 1000, {0}});

    survival_core::Scheduler sched;
    sched.reset(plan, survival_core::Mode::Timed);
    require(sched.is_timed(), "scheduler in timed mode");
    require(!sched.is_finished() && !sched.is_run_over(), "timed run starts active");
    require(sched.remaining_ms() == survival_core::Scheduler::kTimedDurationMs, "starts at 5:00");
    require(sched.display_clock_ms() == 300000u, "display clock shows countdown");

    std::vector<size_t> due;
    sched.tick(250, 0, false, 6, 3, due);
    require(!due.empty(), "spawns normally before 5:00 ends");
    require(sched.remaining_ms() == 299750u, "countdown decreases by dt");

    // Killing a Slasher buys +1s (1000ms) and flashes the bonus on the HUD.
    sched.record_kill(survival_core::EnemyKind::Slasher);
    require(sched.kills() == 1 && sched.score() == 150, "kills scored while timed run active");
    require(sched.remaining_ms() == 300750u, "Slasher kill extends remaining time by +1s");
    require(sched.last_time_bonus_ms() == 1000, "time bonus flash shows +1s");

    // Killing a Pregnant buys +5s (5000ms).
    sched.record_kill(survival_core::EnemyKind::Pregnant);
    require(sched.remaining_ms() == 305750u, "Pregnant kill extends remaining time by +5s");
    require(sched.last_time_bonus_ms() == 5000, "time bonus flash updates to +5s");

    // After 2000ms of ticks, bonus flash expires while remaining_ms drops by 2000ms.
    for (int i = 0; i < 8; ++i) sched.tick(250, 0, false, 6, 3, due);
    require(sched.last_time_bonus_ms() == 0, "time bonus flash clears after duration");
    require(sched.remaining_ms() == 303750u, "remaining time decrements cleanly after bonus");

    // Advance the remaining 303.75s (1215 x 250ms ticks) -> finishes cleanly at 00:00 while elapsed_ms == 306s!
    for (int i = 0; i < 1215; ++i) {
        sched.tick(250, 0, false, 6, 3, due);
    }
    require(sched.is_finished() && sched.is_run_over() && !sched.is_dead(), "timed run completes cleanly at 00:00");
    require(sched.remaining_ms() == 0u, "countdown clamps to 00:00");
    require(sched.elapsed_ms() == 306000u, "total survived elapsed_ms reflects 5:00 + 6s earned");
    require(due.empty(), "spawning stops once timer expires");

    // Kills after completion do not alter score/kills/time.
    sched.record_kill(survival_core::EnemyKind::Brute);
    require(sched.kills() == 2 && sched.score() == 650 && sched.remaining_ms() == 0u, "post-finish kills ignored");
}

void test_chapter_catalog_and_unlocks() {
    require(survival_core::kChapters.size() == 12, "12 story chapters");
    require(survival_core::unlocked_chapter_count("", false, false) == 0,
            "inactive/empty profile locks all 12 chapters");
    require(survival_core::unlocked_chapter_count("06_titan_reactor_01", true, false) == 0,
            "inactive profile stays locked even if stale fields passed");
    require(survival_core::unlocked_chapter_count("", false, true) == 1, "active profile with empty level unlocks ch1");
    require(survival_core::unlocked_chapter_count("01_gov_01", false, true) == 1, "ch1");
    require(survival_core::unlocked_chapter_count("01_gov_04", false, true) == 3, "mines tram maps to ch3");
    require(survival_core::unlocked_chapter_count("03_water_01", false, true) == 6, "waterworks ch6");
    require(survival_core::unlocked_chapter_count("05_tube_03", false, true) == 10, "titan tram maps to ch10");
    require(survival_core::unlocked_chapter_count("01_gov_01", true, true) == 12, "completed game unlocks all 12");
}

// Every number here was read from the iPad game's Tweaks and scoring code.
void test_ipad_scoring_and_credits() {
    using survival_core::EnemyKind;
    using survival_core::Mode;
    using survival_core::Scheduler;
    survival_core::ScenePlan plan;
    plan.zones.push_back({"z1", "S01", "", "slasher", 0.0f, 50.0f, 1});
    plan.waves.push_back({"w1", "S01", "slashers", 0, 1000, 0, 1000, {0}});
    std::vector<size_t> due;

    const std::pair<EnemyKind, int> kill_scores[] = {
        {EnemyKind::Swarm, 50},          {EnemyKind::Slasher, 150},   {EnemyKind::SlasherAlt, 150},
        {EnemyKind::UberSlasher, 300},   {EnemyKind::Exploder, 150},  {EnemyKind::UberExploder, 300},
        {EnemyKind::Lurker, 200},        {EnemyKind::UberLurker, 400}, {EnemyKind::Pregnant, 500},
        {EnemyKind::UberPregnant, 1000}, {EnemyKind::Brute, 5000},    {EnemyKind::UberBrute, 10000},
    };
    for (const auto& [kind, points] : kill_scores) {
        Scheduler one;
        one.reset(plan, Mode::Timed);
        one.record_kill(kind);
        require(one.score() == points && survival_core::kill_score(kind) == points, "points per enemy type");
    }

    // On Nightmare combos pay their Credits but no health; the next run is not affected
    {
        Scheduler hard;
        hard.reset(plan, Mode::Endless);
        hard.set_heals(false);
        for (int hit = 1; hit <= 50; ++hit) require(hard.record_hit() == 0, "no combo health on Nightmare");
        require(hard.credits_earned() == 6650 + 5000, "the same Credits on Nightmare");
        hard.reset(plan, Mode::Endless);
        require(hard.heals(), "a new run heals until told otherwise");
    }

    // Combo levels: 10/20/30/40/50 hits, once each. Endless pays Credits and health.
    Scheduler sched;
    sched.reset(plan, Mode::Endless);
    require(sched.credits_earned() == 0 && sched.last_credits_bonus() == 0, "credits start at 0");
    int health = 0, bonus = 0;
    for (int hit = 1; hit <= 60; ++hit) {
        const int hp = sched.record_hit();
        const int want_hp = hit == 10 ? 5 : hit == 20 ? 15 : hit == 30 ? 25 : hit == 40 ? 35 : hit == 50 ? 100 : 0;
        bonus += hit == 10 ? 50 : hit == 20 ? 100 : hit == 30 ? 500 : hit == 40 ? 1000 : hit == 50 ? 5000 : 0;
        require(hp == want_hp, "combo health by level");
        health += hp;
        require(sched.combo() == hit && sched.score() == hit * 1000, "best combo scores 1000 per hit");
        require(sched.credits_earned() == bonus + hit * 100, "combo Credits plus a tenth of the score");
    }
    require(health == 180 && bonus == 6650, "all five levels paid once");
    require(sched.last_credits_bonus() == 5000, "credit flash shows the last bonus");

    // The combo survives until six seconds pass without a hit; kills do not extend it.
    for (int i = 0; i < 23; ++i) sched.tick(250, 0, false, 6, 3, due);
    sched.record_kill(EnemyKind::Slasher);
    require(sched.combo() == 60, "combo alive at 5.75s");
    require(sched.last_credits_bonus() == 0, "credit flash expires before the combo");
    sched.tick(250, 0, false, 6, 3, due);
    require(sched.combo() == 0 && sched.best_combo() == 60, "combo ends at 6s and the best is kept");
    // Endless also scores 10 points per second survived.
    require(sched.elapsed_ms() == 6000u && sched.score() == 60000 + 150 + 60, "score = combo + kills + time");
    for (int hit = 0; hit < 10; ++hit) sched.record_hit();
    require(sched.best_combo() == 60 && sched.last_credits_bonus() == 50, "a new combo pays its levels again");

    // One explosion striking several enemies shares an ID and counts once.
    sched.reset(plan, Mode::Endless);
    sched.record_hit(7);
    sched.record_hit(7);
    require(sched.combo() == 1, "same hit ID counts once");
    sched.record_hit();
    sched.record_hit(8);
    require(sched.combo() == 3, "hits without an ID always count");

    // 5 Minutes to Kill pays time instead of health, and does not score time.
    sched.reset(plan, Mode::Timed);
    require(sched.credits_earned() == 0 && sched.combo() == 0 && sched.last_credits_bonus() == 0, "reset clears credits");
    for (int hit = 1; hit <= 50; ++hit) require(sched.record_hit() == 0, "no combo health in timed mode");
    require(sched.remaining_ms() == Scheduler::kTimedDurationMs + 38000u, "combo levels add 1+2+5+10+20 seconds");
    require(sched.last_time_bonus_ms() == 20000, "time bonus flash shows the combo bonus");
    sched.tick(250, 0, false, 6, 3, due);
    require(sched.score() == 50000, "timed mode has no survival time score");

    // Brute Credits depend on how quickly it was killed. Each also adds a tenth of its score.
    const std::tuple<EnemyKind, int, int> brutes[] = {
        {EnemyKind::Brute, 59999, 2500 + 500},
        {EnemyKind::Brute, 60000, 1000 + 500},
        {EnemyKind::UberBrute, 59999, 5000 + 1000},
        {EnemyKind::UberBrute, 60000, 2000 + 1000},
        {EnemyKind::UberPregnant, 0, 100},
    };
    for (const auto& [kind, age_ms, credits] : brutes) {
        sched.reset(plan, Mode::Timed);
        sched.record_kill(kind, age_ms);
        require(sched.credits_earned() == credits, "Brute Credits by age");
    }

    // Death stops everything.
    sched.mark_dead();
    const int score = sched.score(), credits = sched.credits_earned();
    sched.record_kill(EnemyKind::UberBrute);
    sched.record_limb_dismemberment();
    require(sched.record_hit() == 0 && sched.score() == score && sched.credits_earned() == credits,
            "nothing is earned after death");
}

void test_hits_that_add_to_the_combo() {
    using survival_core::DamageType;
    using survival_core::hit_adds_to_combo;
    const auto bullet = DamageType::Weapon;
    require(hit_adds_to_combo(bullet, 41, survival_core::kNoHitId), "a shot counts");
    require(!hit_adds_to_combo(bullet, 41, 41), "the same shot does not count twice on one enemy");
    require(hit_adds_to_combo(bullet, 42, 41), "the next shot counts");
    require(!hit_adds_to_combo(bullet, survival_core::kNoHitId, 41), "damage without a shot does not count");
    require(hit_adds_to_combo(DamageType::Explosion, 42, 41) && !hit_adds_to_combo(DamageType::Explosion, 41, 41),
            "explosions follow the shot rule");
    for (const auto type : {DamageType::Amputation, DamageType::Stasis, DamageType::Stomp, DamageType::Cut}) {
        require(hit_adds_to_combo(type, survival_core::kNoHitId, survival_core::kNoHitId), "always counts");
    }
}

void test_story_payout_survives_restarts() {
    const auto is = [](const survival_core::Rewards& r, int credits, int nodes) { return r.credits == credits && r.nodes == nodes; };
    survival_core::StoryPayout payout;
    require(payout.due() && payout.saved().empty(), "due after a level load; a save before payment clears nothing");

    payout.paid(2, {5000, 3});
    require(!payout.due() && payout.slot() == 2, "paid once, to the right slot");

    // Dying or restarting before a save: due again, and the save made by Restart Level must not empty the bank.
    payout.inventory_replaced();
    require(payout.due(), "due again after a restart");
    require(payout.saved().empty(), "a save without the rewards does not clear the bank");

    payout.paid(2, {5000, 3});
    require(payout.slot() == 2 && is(payout.saved(), 5000, 3), "a save with the rewards clears the bank");
    require(payout.saved().empty() && !payout.due(), "the bank is cleared once and not paid again");

    payout.paid(1, {0, 2});
    require(is(payout.saved(), 0, 2), "Power Nodes alone are tracked too");

    survival_core::StoryPayout empty;
    empty.settle_without_payment();
    require(!empty.due() && empty.saved().empty(), "nothing banked: no payment and nothing to clear");

    require(survival_core::story_rewards_message({}).empty(), "nothing to report");
    require(survival_core::story_rewards_message({894, 0}) == "SURVIVAL CREDITS RECEIVED: +894 CR", "Credits only");
    require(survival_core::story_rewards_message({0, 2}) == "SURVIVAL POWER NODES RECEIVED: +2", "Power Nodes only");
    require(survival_core::story_rewards_message({894, 1}) == "SURVIVAL REWARDS RECEIVED: +894 CR, +1 POWER NODE", "one node");
    require(survival_core::story_rewards_message({894, 2}) == "SURVIVAL REWARDS RECEIVED: +894 CR, +2 POWER NODES", "both");
}

void test_patch_android_play_layout() {
    sbin::Database db = build_empty_db({
        {"Layout", {{"layoutId", 13, 0}, {"entities", 17, 4}}},
        {"Entity", {{"entityName", 13, 0}, {"layout", 13, 2}, {"vertices", 17, 4}}},
        {"Vertex", {{"x", 10, 0}, {"y", 10, 4}, {"anchorx", 10, 8}, {"anchory", 10, 12}}},
    });
    const uint16_t s_layout = uint16_t(db.find_struct("Layout"));
    const uint16_t s_entity = uint16_t(db.find_struct("Entity"));
    const uint16_t s_vertex = uint16_t(db.find_struct("Vertex"));
    const int esize = db.struct_size(s_entity);
    const int vsize = db.struct_size(s_vertex);

    auto make_verts = [&](float x0, float y0, float x1, float y1) -> int32_t {
        Bytes vb(size_t(vsize) * 2, 0);
        put(vb, 0, x0);
        put(vb, 4, y0);
        put(vb, 8, 0.5f);
        put(vb, 12, 0.5f);
        put(vb, size_t(vsize) + 0, x1);
        put(vb, size_t(vsize) + 4, y1);
        put(vb, size_t(vsize) + 8, 0.5f);
        put(vb, size_t(vsize) + 12, 0.5f);
        return int32_t(db.add_array(16, s_vertex, 2, vb));
    };
    auto add_layout = [&](const char* lid, const std::vector<std::pair<const char*, const char*>>& ents) {
        Bytes eb;
        for (const auto& [ename, elay] : ents) {
            Bytes e(size_t(esize), 0);
            put(e, 0, db.add_string(ename));
            put(e, 2, db.add_string(elay));
            put(e, 4, make_verts(-10.0f, -10.0f, 10.0f, 10.0f));
            eb.insert(eb.end(), e.begin(), e.end());
        }
        const int32_t earr = int32_t(db.add_array(16, s_entity, uint32_t(ents.size()), eb));
        Bytes l(size_t(db.struct_size(s_layout)), 0);
        put(l, 0, db.add_string(lid));
        put(l, 4, earr);
        db.add_struct_object(s_layout, l);
    };

    add_layout("UI_PLAY", {
        {"HEADER_MAIN", "UI_HEADER_MAIN"},
        {"BTN_STORY", "UI_BUTTON_BOTTOM_LARGE_STORY"},
        {"BTN_CHAPTER", "UI_BUTTON_BOTTOM_LARGE_STORY_CHAPTER"},
        {"BTN_ENDLESS", "UI_BUTTON_BOTTOM_LARGE_SURVIVAL_ENDLESS"},
        {"BTN_TIMED", "UI_BUTTON_BOTTOM_LARGE_SURVIVAL_TIMED"},
        {"INFO_DESCRIPTIONS", "UI_PLAY_INFORMATION"},
        {"BTN_OK", "UI_BUTTON_BOTTOM_SMALL"},
        {"BTN_BACK", "UI_BUTTON_BOTTOM_SMALL"},
    });
    add_layout("UI_PLAY2", {
        {"BTN_STORY", "UI_BUTTON_BOTTOM_LARGE_STORY"},
        {"BTN_ENDLESS", "UI_BUTTON_BOTTOM_LARGE_SURVIVAL_ENDLESS"},
    });

    require(survival_core::patch_android_play_layout(db), "patch_android_play_layout succeeds");

    sbin::Database verify;
    require(verify.parse(db.serialize()), "patched layouts.xml.sb serializes and parses cleanly");
    const int vs_lay = verify.find_struct("Layout");
    const int vs_ent = verify.find_struct("Entity");
    const int vs_vtx = verify.find_struct("Vertex");
    const int o_lid = verify.field_offset(vs_lay, "layoutId");
    const int o_ents = verify.field_offset(vs_lay, "entities");
    const int o_ename = verify.field_offset(vs_ent, "entityName");
    const int o_elay = verify.field_offset(vs_ent, "layout");
    const int o_everts = verify.field_offset(vs_ent, "vertices");
    const int o_vx = verify.field_offset(vs_vtx, "x");
    const int o_vy = verify.field_offset(vs_vtx, "y");

    bool checked_play = false;
    bool checked_play2 = false;
    for (size_t i = 0; i < verify.object_count(); ++i) {
        if (verify.kind(i) != 0 || int(verify.struct_of(i)) != vs_lay) continue;
        const std::string lid = verify.string(get<uint16_t>(verify.body(i) + o_lid));
        const size_t earr = size_t(get<int32_t>(verify.body(i) + o_ents));
        const uint32_t ecnt = verify.array_count(earr);
        const uint32_t estride = verify.array_stride(earr);
        const uint8_t* eb = verify.body(earr);

        if (lid == "UI_PLAY") {
            checked_play = true;
            require(ecnt == 6, "UI_PLAY drops BTN_ENDLESS and BTN_TIMED, keeping 6 entities");
            bool saw_story = false, saw_chapter = false, saw_info = false;
            for (uint32_t k = 0; k < ecnt; ++k) {
                const uint8_t* e = eb + size_t(k) * estride;
                const std::string en = verify.string(get<uint16_t>(e + o_ename));
                const std::string el = verify.string(get<uint16_t>(e + o_elay));
                require(en != "BTN_ENDLESS" && en != "BTN_TIMED", "Survival tiles removed from Android UI_PLAY");
                if (en == "BTN_STORY") {
                    saw_story = true;
                    require(el == "UI_BUTTON_STRETCH", "BTN_STORY uses Android UI_BUTTON_STRETCH");
                    const size_t varr = size_t(get<int32_t>(e + o_everts));
                    const uint8_t* vb = verify.body(varr);
                    const uint32_t vst = verify.array_stride(varr);
                    require(std::fabs(get<float>(vb + o_vx) - survival_core::kAndroidPlayBarLeftX) < 0.01f &&
                            std::fabs(get<float>(vb + o_vy) - survival_core::kAndroidPlayStoryTopY) < 0.01f &&
                            std::fabs(get<float>(vb + vst + o_vx) - survival_core::kAndroidPlayBarRightX) < 0.01f &&
                            std::fabs(get<float>(vb + vst + o_vy) - survival_core::kAndroidPlayStoryBottomY) < 0.01f,
                            "BTN_STORY bar bounds updated");
                } else if (en == "BTN_CHAPTER") {
                    saw_chapter = true;
                    require(el == "UI_BUTTON_STRETCH", "BTN_CHAPTER uses Android UI_BUTTON_STRETCH");
                } else if (en == "INFO_DESCRIPTIONS") {
                    saw_info = true;
                }
            }
            require(saw_story && saw_chapter && saw_info, "Story, Chapter, and Info entities preserved");
        } else if (lid == "UI_PLAY2") {
            checked_play2 = true;
            require(ecnt == 2, "UI_PLAY2 left untouched");
            const uint8_t* e0 = eb;
            require(verify.string(get<uint16_t>(e0 + o_elay)) == "UI_BUTTON_BOTTOM_LARGE_STORY",
                    "UI_PLAY2 sublayouts untouched");
        }
    }
    require(checked_play && checked_play2, "verified both UI_PLAY and untouched UI_PLAY2");
}

void test_survival_ai_pathing_and_spawn_helpers() {
    // Enemy classification
    require(survival_core::is_lurker_enemy(survival_core::EnemyKind::Lurker), "Lurker detected");
    require(survival_core::is_lurker_enemy(survival_core::EnemyKind::UberLurker), "UberLurker detected");
    require(!survival_core::is_lurker_enemy(survival_core::EnemyKind::Slasher), "Slasher is not Lurker");
    require(!survival_core::is_lurker_enemy(survival_core::EnemyKind::Brute), "Brute is not Lurker");

    // Direct-chase ramp slope + chasm ground-continuity predicates
    require(survival_core::should_allow_direct_chase(1.0f, 1.5f, 1.0f), "original <2m vertical allowed");
    require(!survival_core::should_allow_direct_chase(10.0f, 0.0f, 0.85f), "misaligned up vector rejected");
    require(survival_core::should_allow_direct_chase(10.0f, -3.0f, 1.0f), "Miner Threat 30% ramp allowed");
    require(survival_core::should_allow_direct_chase(9.0f, 4.4f, 0.99f), "No Pressure 49% ramp allowed");
    require(!survival_core::should_allow_direct_chase(2.0f, -4.0f, 1.0f), "sheer vertical drop rejected");
    require(!survival_core::should_allow_direct_chase(20.0f, 6.0f, 1.0f), "vertical delta >= 6m rejected");
    require(!survival_core::should_allow_direct_chase(std::nanf(""), 0.0f, 1.0f), "NaN rejected");
    require(survival_core::is_direct_ground_offset_walkable(0.0f), "level floor hit walkable");
    require(survival_core::is_direct_ground_offset_walkable(-0.6f), "gentle ramp curvature walkable");
    require(survival_core::is_direct_ground_offset_walkable(0.5f), "small rise walkable");
    require(!survival_core::is_direct_ground_offset_walkable(1.2f), "missed chasm ray (returned probe_start) rejected");
    require(!survival_core::is_direct_ground_offset_walkable(-2.5f), "deep chasm floor drop rejected");
    require(!survival_core::is_direct_ground_offset_walkable(std::nanf("")), "NaN ground offset rejected");

    // iPad root-level PathNode lookup normalization ("/dspathnode_38" -> "dspathnode_38")
    require(survival_core::normalize_path_node_lookup_name("/dspathnode_38") == "dspathnode_38",
            "leading slash stripped for iPad root-level PathNode refs");
    require(survival_core::normalize_path_node_lookup_name("/paths/nodes/PathNode9_71") == "PathNode9_71",
            "nested path stripped to basename");
    require(survival_core::normalize_path_node_lookup_name("dspathnode_38") == "dspathnode_38",
            "plain node name unchanged");
    require(survival_core::normalize_path_node_lookup_name("").empty(), "empty lookup name unchanged");

    // ActionWander retry cap (~2.5 s total wander before retrying chase)
    {
        survival_core::WanderRetryTracker wt;
        const std::uint32_t brute = 0x20001000u;
        const std::uint32_t slasher = 0x20002000u;
        require(!wt.should_retry(brute, 1000u), "1st wander check (~1s) records start");
        require(!wt.should_retry(brute, 2000u), "2nd wander check (~2s) waits for retry window");
        require(!wt.should_retry(slasher, 2100u), "independent enemy tracks separately");
        require(wt.should_retry(brute, 2600u), "wander retries once >=1500ms past first check (~2.5s total)");
        require(!wt.should_retry(brute, 3600u), "subsequent wander starts fresh after retry");
        // Stale gap (>2.5s) means the enemy left ActionWander naturally and re-entered later.
        require(!wt.should_retry(slasher, 5000u), "stale gap resets wander timer instead of retrying immediately");
        require(wt.should_retry(slasher, 6600u), "fresh wander after stale gap retries at >=1500ms");
        wt.clear();
        require(!wt.should_retry(brute, 6600u), "clear resets tracked wander state");
    }

    // Nearest-band fallback selection (keeps large arenas from picking 60+ m far-wall spawners)
    require(survival_core::select_nearest_band_indices({}).empty(), "empty distances return empty band");
    {
        const auto single = survival_core::select_nearest_band_indices({42.0f});
        require(single.size() == 1 && single[0] == 0, "single distance returned");
    }
    {
        const auto band = survival_core::select_nearest_band_indices({68.7f, 31.2f, 36.5f, 54.0f, 39.2f});
        require(band.size() == 3 && band[0] == 1 && band[1] == 2 && band[2] == 4,
                "nearest band selects zones within +8m of closest (31.2..39.2m) and excludes 54m/68.7m");
    }
    {
        const auto exact = survival_core::select_nearest_band_indices({25.0f, 26.0f, 25.0f}, 0.0f);
        require(exact.size() == 2 && exact[0] == 0 && exact[1] == 2, "zero slack selects exact nearest ties");
    }
    {
        // Miner Threat wave 1 from the player start: 27.1, 1.5, 29.5 and 39.2 m
        const auto away = survival_core::select_nearest_band_indices({27.1f, 1.5f, 29.5f, 39.2f}, 8.0f, 7.0f);
        require(away.size() == 2 && away[0] == 0 && away[1] == 2, "zone beside the player is skipped");
        const auto close = survival_core::select_nearest_band_indices({5.0f, 1.5f}, 8.0f, 7.0f);
        require(close.size() == 2, "close zones are still used when nothing farther exists");
    }
    {
        // Boom Room: the only idle zone within its 20 m range is beside the player, others wait at 22 m
        using Tier = survival_core::SpawnPoolTier;
        const std::vector<float> beside = {1.1f}, away = {4.0f, 22.0f, 45.0f}, none;
        require(survival_core::classify_spawn_distance(1.1f, 0.0f, 20.0f) == Tier::InRange &&
                    survival_core::classify_spawn_distance(22.0f, 0.0f, 20.0f) == Tier::FarFallback,
                "Boom Room zones split at 20 m");
        require(survival_core::select_fallback_tier(beside, away, none) == Tier::FarFallback,
                "point-blank in-range zone gives way to a farther fallback zone");
        const auto band = survival_core::select_nearest_band_indices(away, 8.0f, 7.0f);
        require(band.size() == 1 && band[0] == 1, "22 m zone is picked over the 1.1 m one");
        require(survival_core::select_fallback_tier({1.1f, 24.0f}, away, none) == Tier::InRange,
                "in-range tier is kept when it has a zone past 7 m");
        require(survival_core::select_fallback_tier(beside, {3.0f}, none) == Tier::InRange,
                "point-blank zone is still used when no tier has a farther one");
        require(survival_core::select_fallback_tier(none, {3.0f}, {1.5f}) == Tier::FarFallback &&
                    survival_core::select_fallback_tier(none, none, {1.5f}) == Tier::AnyFallback,
                "empty tiers are skipped in order");
        require(survival_core::should_wait_for_farther_zone(1.1f, true, 2),
                "wave waits when only a point-blank zone is free and a farther one is busy");
        require(!survival_core::should_wait_for_farther_zone(1.1f, true, 0) &&
                    !survival_core::should_wait_for_farther_zone(1.1f, false, 2) &&
                    !survival_core::should_wait_for_farther_zone(7.0f, true, 2),
                "wave does not wait with no enemies alive, no farther zone, or a zone past 7 m");
    }

    // Upper-twin ceiling node detection + component propagation (catches un-twinned dspathnode_147)
    const std::vector<survival_core::PathNodePos> nodes = {
        {78.0f, 0.0f, -25.0f},   // 0: floor node
        {78.0f, 2.73f, -25.0f},  // 1: upper ceiling twin (+2.73m directly above 0)
        {88.0f, 3.0f, -25.0f},   // 2: un-twinned node in upper layer (connected to 1)
        {104.0f, 3.0f, -48.0f},  // 3: ramp top floor node (horizontally far from 0)
        {104.0f, 6.0f, -48.0f},  // 4: upper ceiling twin (+3.0m directly above 3)
        {94.0f, 0.0f, -48.0f},   // 5: ramp bottom floor node (10m horizontally from 3)
    };
    const std::vector<std::pair<std::size_t, std::size_t>> edges = {
        {0, 5}, {5, 3}, {1, 2}, {2, 4},
    };
    const auto upper = survival_core::find_upper_twin_nodes(nodes, edges);
    require(upper.size() == nodes.size(), "upper twin mask size matches");
    require(!upper[0], "floor node 0 not marked upper");
    require(upper[1], "ceiling twin 1 marked upper");
    require(upper[2], "un-twinned upper component node 2 propagated as upper");
    require(!upper[3], "ramp top floor node 3 not marked upper");
    require(upper[4], "ceiling twin 4 marked upper");
    require(!upper[5], "ramp bottom floor node 5 not marked upper");

    // A charging Brute in stasis stays solid
    require(survival_core::should_keep_charge_solid(true, 0x20670016u), "charging in stasis stays solid in Survival");
    require(!survival_core::should_keep_charge_solid(true, 0x20650016u), "a normal charge needs no change");
    require(!survival_core::should_keep_charge_solid(false, 0x20670016u), "Story keeps the original behavior");

    // Miner Threat's ceiling path for Lurkers
    require(survival_core::clings_to_ceiling(-1.0f), "upside-down Lurker is on the ceiling");
    require(!survival_core::clings_to_ceiling(1.0f), "floor Lurker is not on the ceiling");
    require(!survival_core::clings_to_ceiling(0.0f), "wall Lurker is not on the ceiling");
    require(!survival_core::clings_to_ceiling(std::nanf("")), "invalid up direction is not a ceiling");
    require(survival_core::is_ceiling_layer(42, 44), "a few unconfirmed ramp-end nodes still make a ceiling layer");
    require(!survival_core::is_ceiling_layer(20, 44), "stacked floors are not a ceiling layer");
    require(!survival_core::is_ceiling_layer(0, 0), "an arena without an upper layer has no ceiling layer");
    const auto flat = survival_core::mirror_node_through_surface({78.0f, 2.98f, -25.0f}, {0.0f, 1.0f, 0.0f});
    require(std::fabs(flat.pos.y - 2.48f) < 0.001f && flat.pos.x == 78.0f && flat.pos.z == -25.0f,
            "node moves from 0.25 m above the ceiling to 0.25 m below it");
    require(survival_core::clings_to_ceiling(flat.up.y), "mirrored node faces down");
    const auto slope = survival_core::mirror_node_through_surface({0.0f, 1.0f, 0.0f}, {0.0f, 0.96f, -0.28f});
    require(std::fabs(slope.pos.y - 0.52f) < 0.001f && std::fabs(slope.pos.z - 0.14f) < 0.001f,
            "sloped ceiling node moves along the slope's normal");
    require(survival_core::is_embedded_in_ceiling(2.73f, 2.73f), "freshly spawned ceiling Lurker is embedded");
    require(!survival_core::is_embedded_in_ceiling(2.73f - survival_core::kLurkerRestGap, 2.73f),
            "a Lurker at its resting height is left alone");

    // Spawn distance tiering
    using Tier = survival_core::SpawnPoolTier;
    require(survival_core::classify_spawn_distance(14.0f, 0.0f, 99.0f) == Tier::PreferredInRange,
            "14m in [0,99] is PreferredInRange");
    require(survival_core::classify_spawn_distance(35.0f, 0.0f, 99.0f) == Tier::InRange,
            "35m in [0,99] falls back to InRange");
    require(survival_core::classify_spawn_distance(4.0f, 0.0f, 99.0f) == Tier::InRange,
            "4m in [0,99] falls back to InRange");
    require(survival_core::classify_spawn_distance(15.0f, 10.0f, 20.0f) == Tier::PreferredInRange,
            "15m in [10,20] is PreferredInRange");
    require(survival_core::classify_spawn_distance(5.0f, 10.0f, 20.0f) == Tier::FarFallback,
            "5m outside [10,20] is FarFallback");
    require(survival_core::classify_spawn_distance(1.5f, 10.0f, 20.0f) == Tier::AnyFallback,
            "1.5m outside [10,20] is AnyFallback");
    require(survival_core::classify_spawn_distance(3.0f, 0.0f, 5.0f) == Tier::InRange,
            "3m in narrow [0,5] stays InRange");
}

void test_run_end_watch() {
    using Watch = survival_core::RunEndWatch;
    using Step = Watch::Step;
    // Runs one situation at 60 FPS and returns when (in ms) the watch first steps in, or -1.
    const auto first_step = [](Watch& w, int ms, bool dead, bool ended, bool visible, Step want) {
        for (int t = 16; t <= ms; t += 16) {
            const Step s = w.tick(16, dead, ended, visible);
            if (s == Step::None) continue;
            require(s == want, "the watch takes the step the situation calls for");
            return t;
        }
        return -1;
    };

    Watch w;
    require(first_step(w, 60000, false, false, false, Step::None) == -1, "a living player is left alone");
    require(first_step(w, 2500, true, false, false, Step::None) == -1, "a normal death is left alone");
    require(w.dead_ms() > 2400, "the time from death to the end of the run is known");
    require(first_step(w, 2500, true, true, false, Step::None) == -1, "a normal fade is left alone");
    require(first_step(w, 60000, true, true, true, Step::None) == -1, "a visible page is left alone");
    require(first_step(w, 60000, true, true, false, Step::None) == -1, "a page the player leaves is not forced again");

    // The next run starts afresh, also when it ends with the clock and a living player.
    require(w.tick(16, false, false, false) == Step::None, "the next run starts");
    int at = first_step(w, 10000, false, true, false, Step::ShowPage);
    require(at >= Watch::kPageLateMs && at < Watch::kPageLateMs + 20, "a page that does not show is forced");
    require(w.tick(16, false, true, false) == Step::ShowPage, "forcing goes on until the page is visible");
    require(w.tick(16, false, true, true) == Step::None && w.tick(16, false, true, false) == Step::None,
            "and then stops");

    w.reset();
    at = first_step(w, 10000, true, false, false, Step::EndRun);
    require(at >= Watch::kRunEndLateMs && at < Watch::kRunEndLateMs + 20, "a run that does not end is ended");
    require(w.tick(16, true, false, false) == Step::None, "once, not on every frame");
    require(first_step(w, 4000, true, false, false, Step::None) == -1 && w.tick(16, false, false, false) == Step::None &&
                w.dead_ms() == 0, "a revived player starts over");

    w.reset();
    int waited = 0;
    while (w.tick(16, true, false, false, true) == Step::None) waited += 16;
    require(waited >= 9900 && waited <= Watch::kRunEndLateLongMs, "the long death animation is given its time");

    w.reset();
    require(w.tick(60000, true, false, false) == Step::None && w.dead_ms() == Watch::kMaxStepMs,
            "one very long frame does not use up the wait");
    require(w.tick(-5, true, false, false) == Step::None, "a clock that jumps back is harmless");
}

void test_retail_select_layouts_and_results_stats() {
    // 1. Arena & Chapter thumbnails and pagination helpers
    require(std::string(survival_core::kArenas[1].title) == "The Boom Room", "arena 2 retail title");
    for (const auto& a : survival_core::kArenas) {
        require(a.thumbnail && std::string(a.thumbnail).rfind("checkpoints/07_survival_", 0) == 0,
                "survival arena thumbnail path");
    }
    for (const auto& ch : survival_core::kChapters) {
        require(ch.thumbnail && std::string(ch.thumbnail) == std::string("checkpoints/") + ch.level_id + ".tif",
                "chapter thumbnail matches level_id");
    }
    require(survival_core::select_page_count(4) == 2, "4 survival arenas -> 2 pages");
    require(survival_core::select_page_count(12) == 6, "12 chapters -> 6 pages");
    require(survival_core::select_item_index(1, 0) == 2 && survival_core::select_item_index(1, 1) == 3,
            "page 1 maps to items 2 and 3");

    // Page changes never leave a selection on a card that is off-screen
    require(survival_core::select_item_on_page(2, 1) && survival_core::select_item_on_page(3, 1),
            "items 2 and 3 are on page 1");
    require(!survival_core::select_item_on_page(1, 1) && !survival_core::select_item_on_page(4, 1),
            "neighbouring items are not on page 1");
    require(!survival_core::select_item_on_page(survival_core::kNoSelectItem, 0), "no selection is on no page");
    require(survival_core::select_item_for_page(1, 1, true, true) == 2, "paging selects the first enabled card");
    require(survival_core::select_item_for_page(1, 1, false, true) == 3, "paging skips a disabled first card");
    require(survival_core::select_item_for_page(3, 1, true, true) == 3, "on-page selection is kept");
    require(survival_core::select_item_for_page(2, 2, false, false) == survival_core::kNoSelectItem,
            "paging to a fully locked page clears the selection");
    require(survival_core::select_item_for_page(survival_core::kNoSelectItem, 1, true, false) == 2,
            "paging back from a locked page restores a selection");
    require(survival_core::select_item_for_page(2, 0, true, true, true) == 1,
            "stepping back selects the last card of the previous page");
    require(survival_core::select_item_for_page(2, 0, true, false, true) == 0,
            "stepping back falls back to the first card when the last is locked");

    // 2. Per-enemy Normal/Uber kill breakdown, best combo, and limb dismemberment bonus
    survival_core::ScenePlan plan;
    plan.zones.push_back({"z0", "S01", "", "slasher", 0.0f, 50.0f, 1});
    survival_core::WaveSpec w;
    w.actor_name = "w1";
    w.zone_indices = {0};
    plan.waves.push_back(w);
    survival_core::Scheduler sched;
    sched.reset(plan, survival_core::Mode::Endless);

    sched.record_kill(survival_core::EnemyKind::Slasher);
    sched.record_kill(survival_core::EnemyKind::UberSlasher);
    sched.record_kill(survival_core::EnemyKind::Lurker);
    sched.record_kill(survival_core::EnemyKind::UberLurker);
    sched.record_kill(survival_core::EnemyKind::Exploder);
    sched.record_kill(survival_core::EnemyKind::UberExploder);
    sched.record_kill(survival_core::EnemyKind::Pregnant);
    sched.record_kill(survival_core::EnemyKind::UberPregnant);
    sched.record_kill(survival_core::EnemyKind::Swarm);
    sched.record_kill(survival_core::EnemyKind::Brute);
    sched.record_kill(survival_core::EnemyKind::UberBrute);
    const auto& kb = sched.kill_breakdown();
    require(kb.slashers == 1 && kb.uber_slashers == 1, "slasher normal/uber split");
    require(kb.lurkers == 1 && kb.uber_lurkers == 1, "lurker normal/uber split");
    require(kb.exploders == 1 && kb.uber_exploders == 1, "exploder normal/uber split");
    require(kb.pregnants == 1 && kb.uber_pregnants == 1, "pregnant normal/uber split");
    require(kb.swarms == 1 && kb.uber_swarms == 0, "swarm normal/uber split");
    require(kb.brutes == 1 && kb.uber_brutes == 1, "brute normal/uber split");
    require(sched.best_combo() == 0, "kills alone build no combo");

    const int score_before_limbs = sched.score();
    for (int i = 0; i < 3; ++i) sched.record_limb_dismemberment();
    require(sched.limb_dismemberments() == 3, "limb dismemberment count tracked");
    require(sched.score() == score_before_limbs + 3 * 10, "each limb scores 10");

    // 3. Retail Select layout patcher (WINDOW_CONTENT, 2-card panes, BTN_REGION, ICON/ICON_LOCK)
    sbin::Database db = build_empty_db({
        {"Layout", {{"layoutId", 13, 0}, {"entities", 17, 4}}},
        {"Entity", {{"entityName", 13, 0}, {"layout", 13, 2}, {"image", 13, 4}, {"isVisible", 9, 6}, {"vertices", 17, 8}}},
        {"Vertex", {{"x", 10, 0}, {"y", 10, 4}, {"anchorx", 10, 8}, {"anchory", 10, 12}}},
    });
    const uint16_t s_lay = uint16_t(db.find_struct("Layout"));
    const uint16_t s_ent = uint16_t(db.find_struct("Entity"));
    const uint16_t s_vtx = uint16_t(db.find_struct("Vertex"));

    auto add_rect = [&](float x0, float y0, float x1, float y1) {
        Bytes vb(32, 0);
        put(vb, 0, x0);
        put(vb, 4, y0);
        put(vb, 16, x1);
        put(vb, 20, y1);
        return int32_t(db.add_array(16, s_vtx, 2, vb));
    };
    auto make_ent = [&](const char* name, const char* lay, const char* img, uint8_t vis, int32_t vref) {
        Bytes e(size_t(db.struct_size(s_ent)), 0);
        if (name && *name) put(e, 0, db.add_string(name));
        if (lay && *lay) put(e, 2, db.add_string(lay));
        if (img && *img) put(e, 4, db.add_string(img));
        e[6] = vis;
        put(e, 8, vref);
        return e;
    };
    auto add_layout = [&](const char* lid, const std::vector<Bytes>& ents) {
        Bytes arr;
        for (const auto& e : ents) arr.insert(arr.end(), e.begin(), e.end());
        const int32_t earr = int32_t(db.add_array(16, s_ent, uint32_t(ents.size()), arr));
        Bytes l(size_t(db.struct_size(s_lay)), 0);
        put(l, 0, db.add_string(lid));
        put(l, 4, earr);
        db.add_struct_object(s_lay, l);
    };

    add_layout("UI_SURVIVAL_SELECT_ENDLESS",
               {make_ent("SURVIVAL_ENDLESS_WINDOW", "UI_SURVIVAL_SELECT_ENDLESS_WINDOW", "", 1, add_rect(0, 0, 0, 1)),
                make_ent("BTN_ARROW_LEFT", "UI_BUTTON_ARROW_LEFT", "", 1, add_rect(17, 122, 52, 147)),
                make_ent("BTN_ARROW_RIGHT", "UI_BUTTON_ARROW_RIGHT", "", 1, add_rect(-52, 122, -17, 147))});
    add_layout("UI_CHAPTER_SELECT",
               {make_ent("SURVIVAL_CHAPTER_WINDOW", "UI_CHAPTER_SELECT_WINDOW", "", 1, add_rect(-1, 0, 1, 2)),
                make_ent("BTN_ARROW_LEFT", "UI_BUTTON_ARROW_LEFT", "", 1, add_rect(17, 122, 52, 147)),
                make_ent("BTN_ARROW_RIGHT", "UI_BUTTON_ARROW_RIGHT", "", 1, add_rect(-52, 122, -17, 147))});
    add_layout("UI_SURVIVAL_RESULTS_ENDLESS",
               {make_ent("RESULTS_ENDLESS", "UI_SURVIVAL_RESULTS_FRAME_ENDLESS", "", 1, add_rect(-1, -1, 0, 0))});
    add_layout("UI_SURVIVAL_MAIN", {make_ent("BTN_REGION", "", "", 1, add_rect(1, 1, 0, 0))});
    add_layout("UI_CHAPTER_MAIN", {make_ent("BTN_REGION", "", "", 1, add_rect(0, 0, 0, 0))});
    add_layout("UI_SURVIVAL_ON", {make_ent("ICON", "", "framework_mainmenu/prfl_icon.tif", 1, add_rect(0, 0, 10, 10))});
    add_layout("UI_CHAPTER_ON", {make_ent("", "", "icons/icon_lock.tif", 1, add_rect(0, 0, 10, 10))});

    require(survival_core::patch_retail_select_layouts(db, 400.0f), "patch_retail_select_layouts succeeds");

    sbin::Database verify;
    require(verify.parse(db.serialize()), "patched select layouts parse cleanly");
    const int vs_lay = verify.find_struct("Layout");
    const int vs_ent = verify.find_struct("Entity");
    const int vs_vtx = verify.find_struct("Vertex");
    const int o_lid = verify.field_offset(vs_lay, "layoutId");
    const int o_ents = verify.field_offset(vs_lay, "entities");
    const int o_ename = verify.field_offset(vs_ent, "entityName");
    const int o_elay = verify.field_offset(vs_ent, "layout");
    const int o_evis = verify.field_offset(vs_ent, "isVisible");
    const int o_everts = verify.field_offset(vs_ent, "vertices");
    const int o_vx = verify.field_offset(vs_vtx, "x");
    const int o_vax = verify.field_offset(vs_vtx, "anchorx");

    int checked = 0;
    for (size_t i = 0; i < verify.object_count(); ++i) {
        if (verify.kind(i) != 0 || int(verify.struct_of(i)) != vs_lay) continue;
        const std::string lid = verify.string(get<uint16_t>(verify.body(i) + o_lid));
        const size_t earr = size_t(get<int32_t>(verify.body(i) + o_ents));
        const uint32_t ecnt = verify.array_count(earr);
        const uint32_t estride = verify.array_stride(earr);
        const uint8_t* eb = verify.body(earr);
        if (lid == "UI_SURVIVAL_SELECT_ENDLESS" || lid == "UI_CHAPTER_SELECT") {
            require(ecnt == 5, "root select layout has HEADER_MAIN + 2 cards + 2 page arrows");
            require(verify.string(get<uint16_t>(eb + o_ename)) == "HEADER_MAIN", "window replaced with HEADER_MAIN");
            require(verify.string(get<uint16_t>(eb + o_elay)) == "UI_HEADER_MAIN", "HEADER_MAIN uses UI_HEADER_MAIN");
            require(verify.string(get<uint16_t>(eb + estride + o_ename)) == "BTN_CARD_0", "card 0 inserted after header");
            require(verify.string(get<uint16_t>(eb + 2 * estride + o_ename)) == "BTN_CARD_1", "card 1 inserted after header");
            require(verify.string(get<uint16_t>(eb + 3 * estride + o_ename)) == "BTN_PAGE_LEFT", "left arrow renamed to BTN_PAGE_LEFT");
            require(verify.string(get<uint16_t>(eb + 4 * estride + o_ename)) == "BTN_PAGE_RIGHT", "right arrow renamed to BTN_PAGE_RIGHT");
            const size_t arrow = size_t(get<int32_t>(eb + 4 * estride + o_everts));
            require(get<float>(verify.body(arrow) + verify.array_stride(arrow) + o_vx) == 196.0f,
                    "page arrow stays on a 400-unit-wide (5:4) screen");
            ++checked;
        } else if (lid == "UI_SURVIVAL_RESULTS_ENDLESS") {
            const size_t varr = size_t(get<int32_t>(eb + o_everts));
            const uint8_t* vb = verify.body(varr);
            require(std::fabs(get<float>(vb + o_vx) - (-240.0f)) < 0.01f &&
                        std::fabs(get<float>(vb + o_vax) - 0.5f) < 0.01f,
                    "RESULTS_ENDLESS horizontally center-anchored");
            ++checked;
        } else if (lid == "UI_SURVIVAL_ON") {
            require(eb[o_evis] == 0, "placeholder ICON hidden on UI_SURVIVAL_ON");
            ++checked;
        } else if (lid == "UI_CHAPTER_ON") {
            require(verify.string(get<uint16_t>(eb + o_ename)) == "ICON_LOCK", "lock icon named ICON_LOCK");
            require(eb[o_evis] == 0, "layout ICON_LOCK hidden by default");
            ++checked;
        }
    }
    require(checked == 5, "all 5 select/results layout assertions verified");
}

void test_android_select_art_fallback() {
    sbin::Database db = build_empty_db({
        {"Layout", {{"layoutId", 13, 0}, {"entities", 17, 4}}},
        {"Entity", {{"entityName", 13, 0}, {"image", 13, 2}, {"isVisible", 9, 4}, {"vertices", 17, 8}}},
        {"Vertex", {{"x", 10, 0}, {"y", 10, 4}, {"anchorx", 10, 8}, {"anchory", 10, 12}}},
    });
    const uint16_t s_lay = uint16_t(db.find_struct("Layout"));
    const uint16_t s_ent = uint16_t(db.find_struct("Entity"));
    const uint16_t s_vtx = uint16_t(db.find_struct("Vertex"));
    auto add_layout = [&](const char* lid, const std::vector<const char*>& images) {
        Bytes arr;
        for (const char* img : images) {
            Bytes vb(32, 0);
            put(vb, 0, 1.0f);
            put(vb, 16, 2.0f);
            Bytes e(size_t(db.struct_size(s_ent)), 0);
            put(e, 0, db.add_string(img));  // the name only matters for the Options arrows
            put(e, 2, db.add_string(img));
            e[4] = 1;
            put(e, 8, int32_t(db.add_array(16, s_vtx, 2, vb)));
            arr.insert(arr.end(), e.begin(), e.end());
        }
        const int32_t earr = int32_t(db.add_array(16, s_ent, uint32_t(images.size()), arr));
        Bytes l(size_t(db.struct_size(s_lay)), 0);
        put(l, 0, db.add_string(lid));
        put(l, 4, earr);
        db.add_struct_object(s_lay, l);
    };
    add_layout("UI_CHAPTER_ON", {"framework/play_select_bottom_side_on.tif", "framework/play_select_bottom_mdl_on.tif",
                                 "framework_mainmenu/prfl_on_frame.tif"});
    add_layout("UI_BUTTON_ARROW_LEFT_OFF", {"buttons/btn_arrow_menu_off.tif", "icons/icon_arrow_menu.tif"});
    add_layout("UI_OTHER", {"buttons/btn_arrow_menu_off.tif"});
    add_layout("UI_OPTIONS_MAIN", {"BTN_ARROW_RIGHT", "BTN_BACK"});
    require(survival_core::patch_android_select_art(db), "Android select artwork applied");
    // 5:4: 400 units across, so the arrows sit inside the window frame and shrink beside the option rows
    require(survival_core::patch_menu_arrows(db, 400.0f), "menu arrows placed");

    sbin::Database v;
    require(v.parse(db.serialize()), "Android select artwork layouts parse cleanly");
    const int vl = v.find_struct("Layout"), ve = v.find_struct("Entity"), vv = v.find_struct("Vertex");
    int checked = 0;
    for (size_t i = 0; i < v.object_count(); ++i) {
        if (v.kind(i) != 0 || int(v.struct_of(i)) != vl) continue;
        const std::string lid = v.string(get<uint16_t>(v.body(i) + v.field_offset(vl, "layoutId")));
        const size_t arr = size_t(get<int32_t>(v.body(i) + v.field_offset(vl, "entities")));
        auto ent = [&](uint32_t k) { return v.body(arr) + size_t(k) * v.array_stride(arr); };
        auto image = [&](uint32_t k) { return v.string(get<uint16_t>(ent(k) + v.field_offset(ve, "image"))); };
        auto visible = [&](uint32_t k) { return ent(k)[v.field_offset(ve, "isVisible")] != 0; };
        auto x = [&](uint32_t k, uint32_t p) {
            const size_t varr = size_t(get<int32_t>(ent(k) + v.field_offset(ve, "vertices")));
            return get<float>(v.body(varr) + size_t(p) * v.array_stride(varr) + v.field_offset(vv, "x"));
        };
        if (lid == "UI_CHAPTER_ON") {
            require(!visible(0), "side strips hidden");
            require(visible(1) && image(1) == "framework_mainmenu/prfl_on_bg_btm.tif" && x(1, 1) == 154.0f,
                    "one Android plate spans the card");
            require(visible(2) && image(2) == "framework_mainmenu/prfl_on_frame.tif" && x(2, 1) == 2.0f,
                    "artwork Android already has is untouched");
            ++checked;
        } else if (lid == "UI_BUTTON_ARROW_LEFT_OFF") {
            require(image(0) == "buttons/btn_btm_sml_off.tif", "arrow frame replaced");
            require(image(1) == "icons/icon_arrow_right.tif" && x(1, 0) > x(1, 1), "left arrow is mirrored");
            require(std::fabs(x(0, 1) - 22.0f) < 0.01f, "arrow artwork shrinks to the strip beside the rows on 5:4");
            ++checked;
        } else if (lid == "UI_OPTIONS_MAIN") {
            require(x(0, 1) - 5.0f == 196.0f, "Options right arrow stays on a 5:4 screen");
            require(x(1, 0) == 1.0f && x(1, 1) == 2.0f, "other Options widgets stay in place");
            ++checked;
        } else if (lid == "UI_OTHER") {
            require(image(0) == "buttons/btn_arrow_menu_off.tif", "unrelated layouts untouched");
            ++checked;
        }
    }
    require(checked == 4, "all artwork fallback layouts verified");

    // 16:9 and wider: full size, just outside the Options window frame (x -208..197), however wide the screen
    for (const float width : {568.9f, 746.7f}) {
        require(survival_core::menu_arrow_scale(width) == 1.0f, "arrows are full size on wide screens");
        sbin::Database wide;
        require(wide.parse(db.serialize()) && survival_core::patch_menu_arrows(wide, width), "wide menu arrows placed");
        bool seen = false;
        survival_core::detail::edit_layout_entities(
            wide, [](const std::string& l) { return l == "UI_OPTIONS_MAIN"; },
            [&](const std::string&, survival_core::detail::LayoutEntityEdit& e) {
                if (e.name != "BTN_ARROW_RIGHT") return false;
                seen = e.points[1].x - 5.0f == 232.0f && e.points[0].x == 202.0f && e.points[0].ax == 0.5f;
                return false;
            });
        require(seen, "right arrow is attached to the frame edge");
    }
    require(survival_core::menu_arrow_scale(426.7f) == 1.0f, "4:3 keeps full-size arrows");
    require(survival_core::menu_arrow_scale(400.0f) < 0.7f, "5:4 shrinks them");
}

void test_code_ranges() {
    survival_core::CodeRanges ranges;
    require(ranges.empty() && !ranges.contains(0) && !ranges.contains(0x1000), "nothing is in no ranges");
    ranges.add(0x1000, 0x20);
    ranges.add(0x3000, 4);
    require(!ranges.empty() && ranges.contains(0x1000) && ranges.contains(0x101f) && ranges.contains(0x3003), "from the first byte to the last");
    require(!ranges.contains(0xfff) && !ranges.contains(0x1020) && !ranges.contains(0x2000) && !ranges.contains(0x3004) && !ranges.contains(0),
            "and nothing beside or between them");
}

void test_results_count_up() {
    using Count = survival_core::ResultsCount;
    using Format = Count::Format;
    std::vector<std::pair<std::string, std::string>> seen;
    const auto show = [&](const Count::Line& line) { seen.emplace_back(line.entity, line.text); };
    const auto lines = [] {
        return std::vector<Count::Line>{{"kills", 30}, {"none", 0}, {"few", 2}, {"swarms", 0, true, Format::none},
                                        {"best", 5000, false}, {"time", 90000, true, Format::time}};
    };
    Count c;
    require(!c.running() && !c.tick(16, show) && !c.finish(show) && seen.empty(), "nothing to count");
    c.start(lines());
    require(c.running() && !c.counting() && !c.tick(999, show) && !c.counting(), "a second of rest");
    require(!c.tick(1, show) && c.counting() && seen.empty(), "then it starts");
    c.tick(1500, show);
    require(seen.back() == std::pair<std::string, std::string>("kills", "15"), "half of the time, half of the number");
    c.tick(1500, show);
    require(seen.back().second == "30", "each number takes three seconds");
    c.tick(16, show);
    require(seen.back() == std::pair<std::string, std::string>("none", "0"), "a zero is there at once");
    c.tick(299, show);
    require(seen.back() == std::pair<std::string, std::string>("few", "0"), "small numbers count slowly,");
    c.tick(2, show);
    require(seen.back().second == "1", "one in 300 ms");
    c.tick(300, show);
    c.tick(16, show);
    require(seen.back() == std::pair<std::string, std::string>("swarms", "----"), "a line without a number");
    c.tick(16, show);
    require(seen.back() == std::pair<std::string, std::string>("best", "5000"), "a best result is there at once");
    c.tick(1000, show);
    require(seen.back() == std::pair<std::string, std::string>("time", "00:30"), "a time counts up as a time");
    require(c.tick(5000, show) && seen.back().second == "01:30" && !c.running() && !c.counting(), "the last one ends it");
    require(!c.tick(16, show) && !c.finish(show), "once");

    seen.clear();
    c.start(lines());
    require(c.finish(show) && seen.size() == 6 && seen[0].second == "30" && seen[5].second == "01:30" && !c.running(), "a click shows all");
    c.start(lines());
    c.tick(1000, show);
    c.stop();
    require(!c.running() && !c.counting() && !c.finish(show), "leaving the page ends it");
}

void test_when_sounds_play() {
    using namespace survival_sounds;
    using List = std::vector<Sound>;
    require(for_hit(9, false, true).empty() && for_hit(11, true, true).empty() && for_hit(51, false, true).empty(), "an ordinary hit is silent");
    require(for_hit(10, false, true) == List{Sound::health, Sound::credits} && for_hit(40, true, true) == List{Sound::time, Sound::credits}, "a level");
    require(for_hit(50, false, true) == List{Sound::health, Sound::credits, Sound::combo_max}, "the last level");
    require(for_hit(10, false, false) == List{Sound::credits} && for_hit(10, true, false) == List{Sound::time, Sound::credits},
            "no health sound on Nightmare");
    require(is_loss(10, 0) && is_loss(80, 0) && !is_loss(9, 0) && !is_loss(12, 12) && !is_loss(0, 0), "a lost combo");
    require(alarm_wanted(true, 20000) && alarm_wanted(true, 1) && !alarm_wanted(true, 20001) && !alarm_wanted(true, 0) && !alarm_wanted(false, 5000), "the alarm");
}

}  // namespace

int main() {
    test_arena_metadata_and_helpers();
    test_best_results_per_slot();
    test_patch_level_index();
    test_level_ids();
    test_parse_survival_scene();
    test_scheduler_waves_caps_and_scoring();
    test_busy_single_zone_wave10_does_not_starve_earlier_waves();
    test_timed_mode_countdown_and_completion();
    test_chapter_catalog_and_unlocks();
    test_ipad_scoring_and_credits();
    test_hits_that_add_to_the_combo();
    test_story_payout_survives_restarts();
    test_patch_android_play_layout();
    test_survival_ai_pathing_and_spawn_helpers();
    test_run_end_watch();
    test_code_ranges();
    test_results_count_up();
    test_when_sounds_play();
    test_retail_select_layouts_and_results_stats();
    test_android_select_art_fallback();
    std::cout << "survival_mode_tests passed\n";
    return 0;
}
