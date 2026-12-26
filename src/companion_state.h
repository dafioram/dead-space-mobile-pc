// What the companion window shows, copied out of the running game. Reading never changes the game.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "companion_map.h"

namespace companion {

struct WeaponState {
    bool owned = false;
    int clip = 0, clip_size = 0;
    int reserve = 0, reserve_max = 0;  // ammo that is not in the gun; a limit of 0 is unknown
    bool reserve_full() const { return reserve_max > 0 && reserve >= reserve_max; }
};
inline constexpr std::array<const char*, 4> kWeaponNames = {"Plasma Cutter", "Ripper", "Line Gun", "Core Extractor"};

struct SurvivalState {
    bool active = false;
    bool timed = false;  // 5 Minutes to Kill; otherwise Endless
    std::string arena;
    std::uint64_t clock_ms = 0;  // left in 5 Minutes to Kill, survived in Endless
    int wave = 0;
    int combo = 0, combo_ms = 0, combo_window_ms = 1;
    int score = 0, best_score = 0, kills = 0, credits = 0;
};

enum class MarkKind { battery, bench, items, lift, node_lock, oxygen, spawn_point, store };
struct Mark {
    MarkKind kind;
    Point3 at;
};
struct DoorMark {
    Barrier line;
    bool open = false, locked = false;
};
enum class EnemyKind { slasher, lurker, exploder, pregnant, swarm, brute, boss };
struct EnemyMark {
    EnemyKind kind;
    Point3 at;
    float facing_x = 0, facing_y = 0, facing_z = 0;
};

struct MapState {
    std::shared_ptr<const FloorPlan> floor;  // null until the level's floor has been read
    bool room = false;  // a Zero-G room seen from the side: everything here is in its view, which never turns
    Point3 player;
    float facing_x = 0, facing_y = 0, facing_z = -1;
    std::vector<DoorMark> doors;
    std::vector<Mark> marks;  // items only where the player has been
    std::vector<EnemyMark> enemies;
    bool has_target = false;
    bool target_unknown = false;  // there is one, but the game does not say where
    bool target_hidden = false;  // it has a distance, but no place on this map
    Point3 target;
    std::vector<Point3> route;  // empty if there is no known way
    float target_m = 0;         // along the route, or straight if there is none
};

struct State {
    bool playing = false;  // a player exists; everything below is only meaningful then
    float health = 0, health_max = 0;
    float oxygen = 0, oxygen_max = 0;  // seconds
    bool oxygen_in_use = false;        // no air here, or still refilling
    float oxygen_station_m = -1;       // straight line to the nearest one while in use; -1 = none
    int stasis = 0, stasis_max = 0;    // charges
    float stasis_recharged = 0;        // how much of the next charge is back, 0 to 1
    std::array<WeaponState, kWeaponNames.size()> weapons;
    int current_weapon = -1;  // index into weapons; -1 if none of them
    int credits = 0, nodes = 0;
    std::string objective;       // UTF-8, in the game's language; may be empty
    std::string chapter, title;  // "Chapter 5", "Leaving Traces"
    SurvivalState survival;
    MapState map;
};

// Main thread, between game frames.
State read_state();

// ---- rules used by the pages

enum class Level { good, low, critical };
// The controller light bar and the RIG in the game change colour at the same points.
inline Level level_of(float value, float max) {
    const float f = max > 0 ? value / max : 0.0f;
    return f <= 0.25f ? Level::critical : f <= 0.5f ? Level::low : Level::good;
}

// All the ammo for a weapon: low when it is less than half a clip.
inline Level ammo_level(const WeaponState& w) {
    const int rounds = w.clip + w.reserve;
    return rounds == 0 ? Level::critical : rounds * 2 < w.clip_size ? Level::low : Level::good;
}

// `level` is the game's own: all charges and the part of the next one that is back, 0 to 1.
inline float recharged_part(float level, int charges, int max) {
    if (charges >= max) return 0.0f;
    const float part = level * float(max) - float(charges);
    return part > 0.0f ? (part < 1.0f ? part : 1.0f) : 0.0f;
}

// The page always fills the window: its corners are the window's. Sizes are in drawing units.
struct Page {
    bool small = false;  // fewer, larger values
    float width = 0, height = 0;
};
// `text_scale` is the display's. The large page is at least 1200 x 1000; below 0.6 of that, its text is too small.
inline Page page_for(int window_w, int window_h, float text_scale) {
    const float w = float(window_w > 0 ? window_w : 1), h = float(window_h > 0 ? window_h : 1);
    const auto scale = [&](float least_w, float least_h) { return w / least_w < h / least_h ? w / least_w : h / least_h; };
    const bool small = scale(1200, 1000) < 0.6f * (text_scale > 0 ? text_scale : 1.0f);
    const float unit = small ? scale(540, 360) : scale(1200, 1000);
    return {small, w / unit, h / unit};
}

inline std::string with_thousands(int value) {
    std::string digits = std::to_string(value < 0 ? -std::int64_t(value) : std::int64_t(value));
    for (int at = int(digits.size()) - 3; at > 0; at -= 3) digits.insert(std::size_t(at), ",");
    return value < 0 ? "-" + digits : digits;
}

// Ammo that is not in the gun.
inline std::string extra_text(int rounds) { return (rounds > 0 ? "+" : "") + with_thousands(rounds); }

inline std::string clock_text(std::uint64_t ms) {
    const std::uint64_t s = ms / 1000;
    const std::string seconds = std::to_string(s % 60);
    return std::to_string(s / 60) + (seconds.size() < 2 ? ":0" : ":") + seconds;
}

}  // namespace companion
