// --map FILE: play a map that is not in the game, e.g. one made with a level editor, without a changed APK.
// It stands in for the first level: a new game starts in it. In published/data/level_index.sb that level gets another file and
// environment, and the file is served under published/maps. Both exist in memory only. The level keeps its id, so that saves
// name a level the game has: it crashes on any other, already where it shows the slots.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "sbin.h"

namespace custom_map {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::string_view kStandsInFor = "01_gov_01", kMapFile = "custom_map.scene.sb";

struct Scene {
    std::string environment;           // file name of the model most of the map is made of
    std::vector<std::string> models;   // of all models its objects come from
    bool has_start = false;            // where the player begins
};

// What the game and the port have to know about a map. False if the file is not one.
inline bool read_scene(const Bytes& file, Scene& out) {
    out = {};
    sbin::Database db;
    if (file.empty() || !db.parse(file) || db.find_struct("actor") < 0) return false;
    std::map<int, int> prefab_offset;  // by struct
    std::map<std::string, int> uses;
    const auto look = [&](const std::uint8_t* record, int type) {
        auto it = prefab_offset.find(type);
        if (it == prefab_offset.end()) it = prefab_offset.emplace(type, db.field_offset(type, "prefab")).first;
        if (it->second < 0) return;
        std::uint16_t name = 0;
        std::memcpy(&name, record + it->second, sizeof name);
        const std::string& prefab = db.string(name);  // "/env_mines.m3g/env_cor_s/mesh"
        if (prefab.find("player_start") != std::string::npos) out.has_start = true;
        const std::size_t end = prefab.find(".m3g/");
        if (prefab.size() > 1 && prefab[0] == '/' && end != std::string::npos) uses[prefab.substr(1, end + 3)]++;
    };
    for (std::size_t i = 0; i < db.object_count(); ++i) {
        const std::uint8_t* body = db.body(i);
        if (!body) continue;
        if (db.kind(i) == 0) {
            look(body, int(db.struct_of(i)));
        } else if (db.kind(i) == 2 && db.array_elem_type(i) == 16) {
            for (std::uint32_t k = 0; k < db.array_count(i); ++k) look(body + std::size_t(k) * db.array_stride(i), int(db.array_struct(i)));
        }
    }
    int most = 0;
    for (const auto& [model, count] : uses) {
        out.models.push_back(model);
        if (count > most && model.find("env_") != std::string::npos) most = count, out.environment = model;
    }
    return true;
}

// The level list with the map in place of the first level. After it comes the main menu.
inline bool put_in(const Bytes& list, const std::string& environment, Bytes& out) {
    out.clear();
    sbin::Database db;
    if (list.empty() || !db.parse(list)) return false;
    const int level = db.find_struct("Level");
    if (level < 0) return false;
    const int o_id = db.field_offset(level, "LevelId"), o_map = db.field_offset(level, "Map"), o_environment = db.field_offset(level, "Environment"),
              o_next = db.field_offset(level, "NextLevel");
    if (o_id < 0 || o_map < 0 || o_environment < 0 || o_next < 0) return false;
    const std::uint16_t values[] = {db.add_string(std::string(kMapFile)), db.add_string(environment), 0};
    const int offsets[] = {o_map, o_environment, o_next};
    bool done = false;
    for (std::size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != 16 || int(db.array_struct(i)) != level) continue;
        std::uint8_t* row = db.body(i);
        const std::uint32_t stride = db.array_stride(i);
        if (!row || stride < std::uint32_t(db.struct_size(level))) continue;
        for (std::uint32_t k = 0; k < db.array_count(i); ++k, row += stride) {
            std::uint16_t id = 0;
            std::memcpy(&id, row + o_id, sizeof id);
            if (db.string(id) != kStandsInFor) continue;
            for (int n = 0; n < 3; ++n) std::memcpy(row + offsets[n], &values[n], sizeof values[n]);
            done = true;
        }
    }
    if (done) out = db.serialize();
    return done && !out.empty();
}

// Reads the map and checks it: is it one, and does the game have its models? Empty if it can be played, else what is wrong with
// it, for the player. `model_exists`: by file name.
std::string open(const std::string& path, const std::function<bool(const std::string&)>& model_exists);
bool active();
// The two files above, or null. `list` returns the level list without the map.
std::shared_ptr<const Bytes> asset(const std::string& path, const std::function<Bytes()>& list);
// With --data, --map keeps the saves in that folder. It must not be one that has the player's own.
bool saves_are_apart(const std::string& data, const std::string& own);
// In the first level Slashers do not grab the player. With a map they do. Called after library loading, before any guest code runs.
bool install();

}  // namespace custom_map
