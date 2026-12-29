// --map FILE (custom_map.h). All files here are made up.
#include "custom_map.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
using custom_map::Bytes;
namespace fs = std::filesystem;
std::unordered_map<std::string, u32> g_symbols;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}
template <class T>
void append(Bytes& b, T v) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof v);
}
void put(Bytes& b, std::size_t at, std::uint16_t v) { std::memcpy(b.data() + at, &v, sizeof v); }

// An empty database with these structs; every field is a string.
sbin::Database schema(const std::vector<std::pair<std::string, std::vector<std::string>>>& structs) {
    std::vector<std::string> strings;
    const auto intern = [&](const std::string& s) { return strings.push_back(s), std::uint16_t(strings.size()); };
    Bytes structures, fields, text, headers, data, file{'S', 'B', 'I', 'N'};
    std::uint16_t count = 0;
    for (const auto& [name, members] : structs) {
        append(structures, intern(name)), append(structures, count), append(structures, std::uint16_t(members.size()));
        std::uint16_t offset = 0;
        for (const auto& member : members) {
            append(fields, intern(member)), append(fields, std::uint16_t(13)), append(fields, offset), append(fields, std::uint16_t(0));
            offset += 2, ++count;
        }
    }
    append(text, std::uint32_t(strings.size()));
    for (const auto& s : strings) append(text, std::uint32_t(s.size())), text.insert(text.end(), s.begin(), s.end());
    append(headers, std::uint32_t(2)), append(data, std::uint16_t(5)), append(data, std::uint16_t(0)), append(data, std::uint32_t(0));
    append(file, std::uint32_t(2));
    for (const auto& [tag, body] : {std::pair{"STRU", structures}, {"FIEL", fields}, {"STRS", text}, {"OHDR", headers}, {"DATA", data}}) {
        file.insert(file.end(), tag, tag + 4);
        append(file, std::uint32_t(body.size())), append(file, std::uint32_t(0));
        file.insert(file.end(), body.begin(), body.end());
        while (file.size() % 4) file.push_back(0);
    }
    sbin::Database db;
    require(db.parse(file), "the made-up file can be read");
    return db;
}
Bytes rows(sbin::Database& db, const std::string& type, const std::vector<std::vector<std::string>>& values) {
    const int size = db.struct_size(db.find_struct(type));
    Bytes out;
    for (const auto& row : values) {
        Bytes one(std::size_t(size), 0);
        for (std::size_t i = 0; i < row.size(); ++i) put(one, i * 2, row[i].empty() ? std::uint16_t(0) : db.add_string(row[i]));
        out.insert(out.end(), one.begin(), one.end());
    }
    return out;
}
Bytes map_of(const std::vector<std::string>& prefabs, bool as_array = true) {
    auto db = schema({{"actor", {"name", "prefab"}}, {"node", {"prefab"}}});
    for (const auto& prefab : prefabs) {
        const Bytes row = rows(db, "actor", {{"thing", prefab}});
        if (as_array)
            db.add_array(16, std::uint16_t(db.find_struct("actor")), 1, row);
        else
            db.add_struct_object(std::uint16_t(db.find_struct("actor")), row);
    }
    return db.serialize();
}
const std::vector<std::string> kRooms = {"/env_mines.m3g/env_cor/mesh", "/env_gov.m3g/env_room", "/env_mines.m3g/env_door", "/slasher.m3g/a", "/slasher.m3g/b",
                                         "/slasher.m3g/c",              "/spawns.prefabs.xml/x", "/player_start.prefab.xml/player_start", ""};

void test_reading_a_map() {
    for (const bool as_array : {true, false}) {
        custom_map::Scene scene;
        require(custom_map::read_scene(map_of(kRooms, as_array), scene), "a map");
        require(scene.environment == "env_mines.m3g", "its environment is what most of its rooms are from, not the most used model");
        require(scene.models == std::vector<std::string>{"env_gov.m3g", "env_mines.m3g", "slasher.m3g"}, "all models, once each");
        require(scene.has_start, "and the player can start");
    }
    custom_map::Scene scene;
    require(custom_map::read_scene(map_of({"/prototype_env_generic.m3g/a"}), scene) && scene.environment == "prototype_env_generic.m3g" && !scene.has_start,
            "the game's generic rooms are an environment too");
    require(custom_map::read_scene(map_of({"/slasher.m3g/a", "x.m3g", "/"}), scene) && scene.environment.empty(), "no rooms, no environment");
    require(!custom_map::read_scene({}, scene) && !custom_map::read_scene(Bytes(200, 0x41), scene), "not any file is a map");
    require(!custom_map::read_scene(schema({{"Level", {"LevelId"}}}).serialize(), scene), "nor any of the game's databases");
}

Bytes level_list(const std::string& first) {
    auto db = schema({{"Level", {"LevelId", "Map", "Environment", "NextLevel"}}, {"Chapter", {"LevelId"}}});
    const Bytes levels = rows(db, "Level", {{first, "a.scene.sb", "env_a.m3g", "01_gov_02"}, {"01_gov_02", "b.scene.sb", "env_b.m3g", "01_gov_03"}});
    db.add_array(16, std::uint16_t(db.find_struct("Level")), 2, levels);
    const Bytes chapters = rows(db, "Chapter", {{"01_gov_01"}});
    db.add_array(16, std::uint16_t(db.find_struct("Chapter")), 1, chapters);
    return db.serialize();
}
void test_level_list() {
    Bytes out;
    require(custom_map::put_in(level_list("01_gov_01"), "env_mines.m3g", out), "the map takes the first level's place");
    sbin::Database db;
    require(db.parse(out), "the list can still be read");
    bool found = false;
    for (std::size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != 16 || int(db.array_struct(i)) != db.find_struct("Level")) continue;
        const auto text = [&](int row, int field) {
            std::uint16_t v = 0;
            std::memcpy(&v, db.body(i) + std::size_t(row) * db.array_stride(i) + field * 2, sizeof v);
            return db.string(v);
        };
        require(text(0, 0) == "01_gov_01" && text(0, 1) == custom_map::kMapFile && text(0, 2) == "env_mines.m3g" && text(0, 3).empty(), "same id, other map, nothing after it");
        require(text(1, 0) == "01_gov_02" && text(1, 1) == "b.scene.sb" && text(1, 2) == "env_b.m3g" && text(1, 3) == "01_gov_03", "other levels are as before");
        found = true;
    }
    require(found, "the levels are there");
    require(!custom_map::put_in(level_list("other"), "env_mines.m3g", out) && out.empty(), "without a first level there is no place for it");
    require(!custom_map::put_in({}, "env_mines.m3g", out) && !custom_map::put_in(map_of(kRooms), "env_mines.m3g", out), "nor in a file that is no list");
}

void test_opening(const fs::path& folder) {
    const auto write = [&](const char* name, const Bytes& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        return (folder / name).string();
    };
    const auto any = [](const std::string&) { return true; };
    const auto list = [] { return level_list("01_gov_01"); };
    const Bytes map = map_of(kRooms);
    require(!custom_map::asset("published/data/level_index.sb", list) && !custom_map::active(), "without --map nothing changes");
    require(custom_map::open(write("mod corridor.scene.sb", map), any).empty() && custom_map::active(), "a good map");
    const auto file = custom_map::asset("published/maps/custom_map.scene.sb", list);
    require(file && *file == map, "is what the game gets");
    Bytes expected;
    require(custom_map::put_in(list(), "env_mines.m3g", expected), "the list");
    const auto changed = custom_map::asset("published/data/level_index.sb", list);
    require(changed && *changed == expected, "with the map in it");
    require(!custom_map::asset("published/maps/01_gov_01.scene.sb", list) && !custom_map::asset("published/models/env_mines.m3g", list), "everything else is the game's");
    const auto wrong = [&](const std::string& path, const std::string& says, const std::function<bool(const std::string&)>& models) {
        const std::string why = custom_map::open(path, models);
        require(why.find(says) != std::string::npos && !custom_map::active(), "a clear message, and no map");
    };
    wrong((folder / "missing.scene.sb").string(), "no file", any);
    wrong(folder.string(), "no file", any);
    wrong("", "no file", any);
    wrong(write("text.scene.sb", Bytes(300, 'x')), "not a map", any);
    wrong(write("half.scene.sb", Bytes(map.begin(), map.begin() + std::ptrdiff_t(map.size() / 2))), "not a map", any);
    wrong(write("empty_rooms.scene.sb", map_of({"/slasher.m3g/a"})), "no rooms", any);
    wrong((folder / "mod corridor.scene.sb").string(), "slasher.m3g", [](const std::string& model) { return model != "slasher.m3g"; });

    // Files that open but cannot be read, as on a failing disk
#if defined(_WIN32)
    const std::string locked = write("locked.scene.sb", map);
    const HANDLE lock = CreateFileA(locked.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE && LockFile(lock, 0, 0, 1, 0), "a locked file");
    wrong(locked, "cannot be read", any);
    CloseHandle(lock);
#elif defined(__linux__)
    wrong("/proc/self/mem", "cannot be read", any);  // a regular file whose first page is never readable
#endif
}

void test_saves(const fs::path& folder) {
    const std::string own = (folder / "userdata").string();
    fs::create_directories(folder / "userdata");
    require(custom_map::saves_are_apart((folder / "mapsaves").string(), own), "another folder is fine, also a new one");
    require(!custom_map::saves_are_apart(own, own) && !custom_map::saves_are_apart("", own), "the player's own saves are not");
    require(!custom_map::saves_are_apart(own + "/", own) && !custom_map::saves_are_apart((folder / "x" / ".." / "userdata").string(), own), "however they are written");
}

void test_slashers(const fs::path& folder) {
    constexpr u32 kAt = 0x170760, kExpected = 0xebffeb40;
    require(mem::init(), "synthetic guest reservation");
    mem::commit(mem::ELF_BASE, 0x180000);
    const auto word = [] { return mem::r32(mem::ELF_BASE + kAt); };
    mem::w32(mem::ELF_BASE + kAt, kExpected);
    g_symbols = {{"_ZNK17GameObjectSlasher10canGrappleEv", mem::ELF_BASE + 0x170714}};
    require(!custom_map::active() && custom_map::install() && word() == kExpected, "without --map the first level stays as it is");
    require(custom_map::open((folder / "mod corridor.scene.sb").string(), [](const std::string&) { return true; }).empty(), "with a map");
    mem::w32(mem::ELF_BASE + kAt, 1);
    require(!custom_map::install() && word() == 1, "unfamiliar code is left alone");
    mem::w32(mem::ELF_BASE + kAt, kExpected);
    require(custom_map::install() && word() == 0xe3a00001, "Slashers grab as in any other level");
}
}  // namespace

namespace elf {
u32 find(const std::string& name) {
    const auto it = g_symbols.find(name);
    return it == g_symbols.end() ? 0 : it->second;
}
}  // namespace elf
namespace logging {
void write(char, const char*, ...) {}
}  // namespace logging

int main() {
    const fs::path folder = fs::temp_directory_path() / "deadspace_custom_map_tests";
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    int result = 0;
    try {
        fs::create_directories(folder);
        test_reading_a_map();
        test_level_list();
        test_opening(folder);
        test_saves(folder);
        test_slashers(folder);
        std::cout << "Custom map tests passed; no game executed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(folder, ignored);
    return result;
}
