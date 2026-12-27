#include "survival_save.h"

#include <algorithm>
#include <array>
#include <climits>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <vector>

#include "log.h"
#include "log_path.h"
#include "save_io.h"
#include "save_validation.h"
#include "settings.h"
#include "survival_mode_core.h"

namespace survival_save {
namespace {

using survival_core::kSaveSlots;

// Notes in the file while values are taken over from another one, for a game that ends between the two writes: the next
// start must not add the same Credits again. The first is their number, the second is 1.
constexpr const char* kMoved = "credits_moved";
constexpr const char* kMovedText = "ini_moved";
constexpr const char* kValid = "valid";  // the iPad: 1 as soon as anything was saved

// All numbers of a file. Those of the root object have their own name, those of an arena's object "object/name".
using Values = std::map<std::string, int>;

// Where the iPad keeps a value: "endless_best_score_01" is endless_best_score in the object survival_survival_01, named
// after the arena's level.
std::string place_of(const std::string& key) {
    if (key.size() > 3 && key.compare(key.size() - 3, 2, "_0") == 0)
        if (const auto* arena = survival_core::find_arena_by_number(key.back() - '0'))
            return std::string("survival_") + arena->level_id + "/" + key.substr(0, key.size() - 3);
    return key;
}

// The SBIN container, as far as this file needs it: a root object with numbers and one level of objects with numbers.
constexpr uint16_t kInt32 = 5, kObject = 15;
constexpr uint32_t kDictionary = 1;  // kind of object

struct Out {
    std::string bytes;
    void u16(size_t v) { bytes += char(v & 0xff), bytes += char(v >> 8 & 0xff); }
    void u32(size_t v) { u16(v & 0xffff), u16(v >> 16 & 0xffff); }
};

std::string encode(const Values& values) {
    std::vector<std::string> names;
    const auto name = [&](const std::string& s) {
        auto it = std::find(names.begin(), names.end(), s);
        if (it == names.end()) it = names.insert(it, s);
        return size_t(it - names.begin()) + 1;
    };
    std::map<std::string, Values> objects;  // the root is ""
    objects[""];
    for (const auto& [place, value] : values) {
        const size_t slash = place.find('/');
        if (slash == std::string::npos) objects[""][place] = value;
        else objects[place.substr(0, slash)][place.substr(slash + 1)] = value;
    }
    Out data, headers;
    data.u16(0), data.u16(4);  // an empty object: the game leaves the start of the data unused
    for (const auto& [object, numbers] : objects) {
        const size_t count = numbers.size() + (object.empty() ? objects.size() - 1 : 0);
        headers.u32(data.bytes.size() << 3 | kDictionary);
        data.u16(count), data.u16(4 + 12 * count);
        size_t at = 4;
        const auto entry = [&](const std::string& key, uint16_t type, uint32_t value) {
            data.u16(name(key)), data.u16(type), data.u32(at + 8), data.u32(value);
            at += 12;
        };
        for (const auto& [key, value] : numbers) entry(key, kInt32, uint32_t(value));
        if (object.empty())
            for (uint32_t index = 1; const auto& child : objects)
                if (!child.first.empty()) entry(child.first, kObject, index++);
    }
    Out strings, symbols, file;
    strings.u32(names.size());
    for (const auto& s : names) strings.u32(s.size()), strings.bytes += s;
    symbols.u32(0);
    file.bytes = "SBIN";
    file.u32(2);
    const auto chunk = [&](const char* tag, const std::string& body) {
        uint32_t hash = 0x811c9dc5;
        for (const char c : body) hash = (hash * 0x01000193u) ^ uint8_t(c);
        file.bytes += tag;
        file.u32(body.size()), file.u32(hash);
        file.bytes += body;
        while (file.bytes.size() % 4) file.bytes += '\0';
    };
    chunk("STRU", ""), chunk("FIEL", ""), chunk("ENUM", ""), chunk("OHDR", headers.bytes), chunk("DATA", data.bytes);
    chunk("STRS", strings.bytes), chunk("SYMB", symbols.bytes);
    return file.bytes;
}

// Nothing for a damaged file, and for one with anything that encode() could not write again.
std::optional<Values> decode(const std::string& bytes) {
    const std::span file(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
    if (save_validation::inspect(file).status != save_validation::Status::valid) return {};  // (so all below is in bounds)
    const auto u16 = [&](size_t p) { return uint32_t(file[p] | file[p + 1] << 8); };
    const auto u32 = [&](size_t p) { return u16(p) | u16(p + 2) << 16; };
    std::map<std::string, size_t> chunks;
    for (size_t p = 8; p < file.size(); p = (p + 12 + u32(p + 4) + 3) & ~size_t(3)) chunks[bytes.substr(p, 4)] = p + 12;
    const size_t headers = chunks["OHDR"], data = chunks["DATA"];
    std::vector<std::string> names{""};
    size_t string = chunks["STRS"] + 4;
    for (uint32_t left = u32(string - 4); left > 0; left--) {
        names.push_back(bytes.substr(string + 4, u32(string)));
        string += 4 + names.back().size();
    }
    Values values;
    const auto read_object = [&](const auto& self, uint32_t index, const std::string& prefix) {
        const uint32_t header = u32(headers + 4 * index);
        if ((header & 7) != kDictionary) return false;
        const size_t object = data + (header >> 3);
        size_t at = 4;
        for (uint32_t left = u16(object); left > 0; left--) {
            at = (at + 1) & ~size_t(1);
            const std::string& key = names[u16(object + at)];
            const uint32_t type = u16(object + at + 2);
            const size_t value = object + u32(object + at + 4);
            if (key.find('/') != std::string::npos) return false;
            if (type == kInt32) values[prefix + key] = int(u32(value));
            else if (type != kObject || !prefix.empty() || u32(value) == 0xffffffff || !self(self, u32(value), key + "/")) return false;
            at = value - object + 4;
        }
        return true;
    };
    if (!read_object(read_object, 0, "")) return {};
    return values;
}

struct Slot {
    Values values;
    bool unreadable = false;  // there is a file, but it could not be read: do not replace it
};
std::mutex g_lock;
std::string g_folder;
std::array<Slot, kSaveSlots> g_slots;

std::filesystem::path file_of(int slot, const char* extension = ".sb") {
    return save_io::utf8_path(g_folder) / ("0" + std::to_string(slot) + "_SurvivalSave" + extension);
}

// The whole file; nothing if it cannot be read. (istreambuf_iterator throws on a read error with libstdc++.)
std::optional<std::string> contents(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::string bytes;
    char block[4096];
    while (f.read(block, sizeof block) || f.gcount() > 0) bytes.append(block, size_t(f.gcount()));
    if (f.bad()) return {};
    return bytes;
}

void read(int slot) {
    Slot& s = g_slots[size_t(slot)];
    s = {};
    const auto path = file_of(slot);
    std::error_code error;
    if (!std::filesystem::exists(path, error) && !error) return;
    const auto bytes = contents(path);
    if (auto values = bytes ? decode(*bytes) : std::nullopt) s.values = std::move(*values);
    else s.unreadable = true;
    if (s.unreadable) LOGE("[save-io] Survival save read FAILED path=%s; it is left alone", logging::display_path(save_io::path_utf8(path)).c_str());
}

bool write(int slot) {
    const Slot& s = g_slots[size_t(slot)];
    if (g_folder.empty()) return true;
    if (s.unreadable) return false;
    std::error_code error;
    std::filesystem::create_directories(save_io::utf8_path(g_folder), error);  // (atomic_text reports it if this fails)
    Values values = s.values;
    if (!values.empty()) values[kValid] = 1;
    return save_io::atomic_text(file_of(slot), encode(values));
}

void add(int& value, int more) { value = int(std::min<long long>(kMaxWaiting, (long long)value + std::max(0, more))); }

// A result as older versions kept it; they had the best time in seconds.
void keep_better(Values& values, const std::string& key, int old) {
    if (key.find("best_time") != std::string::npos) old = int(std::min<long long>(INT_MAX, old * 1000LL));
    int& value = values[place_of(key)];
    value = std::max(value, old);
}

void take_over_text(int slot) {
    Slot& s = g_slots[size_t(slot)];
    const auto path = file_of(slot, ".ini");
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        if (s.values.erase(kMovedText)) write(slot);
        return;
    }
    if (!s.values.contains(kMovedText)) {
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream in(line);
            std::string key, equals;
            int value = 0;
            if (!(in >> key >> equals >> value) || equals != "=" || key[0] == '#') continue;
            if (key == kCredits || key == kNodes) add(s.values[key], value);
            else keep_better(s.values, key, value);
        }
        if (!f.is_open() || f.bad()) {
            LOGE("[save-io] Survival text read FAILED path=%s; it is left alone", logging::display_path(save_io::path_utf8(path)).c_str());
            return;
        }
        s.values[kMovedText] = 1;
        if (!write(slot)) return;  // the text is still there: next time
        LOGI("[survival] slot %d: results, Credits and Power Nodes moved from the text file to the .sb file", slot);
    }
    std::filesystem::rename(path, file_of(slot, ".ini.bak"), error);
    if (error) LOGW("[save-io] cannot rename %s: %s", logging::display_path(save_io::path_utf8(path)).c_str(), error.message().c_str());
    else if (s.values.erase(kMovedText)) write(slot);
}

void take_over_settings(int slot) {
    Slot& s = g_slots[size_t(slot)];
    const std::string old_bests = "survival_slot_" + std::to_string(slot) + "_";
    const std::string old_credits = "survival_pending_credits_slot_" + std::to_string(slot);
    const int credits = std::max(0, settings::get_int(old_credits, 0));
    bool found = credits > 0;
    for (int arena = 1; arena <= 4; arena++)
        for (const bool timed : {false, true})
            for (const char* metric : {"best_time", "best_kills", "best_score", "best_combo"}) {
                const std::string key = survival_core::best_key(metric, arena, timed);
                const int old = settings::get_int(old_bests + key, 0);
                if (old <= 0) continue;
                found = true;
                keep_better(s.values, key, old);
            }
    if (!found) {
        s.values.erase(kMoved);
        return;
    }
    if (credits > 0 && s.values[kMoved] != credits) {
        add(s.values[kCredits], credits);
        s.values[kMoved] = credits;
    }
    if (!write(slot)) return;  // still in port_settings.ini: next time
    LOGI("[survival] slot %d: results and %d Credits moved from port_settings.ini to the save folder", slot, credits);
    settings::erase_prefix(old_bests);
    settings::erase_key(old_credits);
    if (settings::save() && s.values.erase(kMoved)) write(slot);
}

bool valid(int slot) { return slot >= 0 && slot < kSaveSlots; }

}  // namespace

void load(const std::string& folder) {
    std::lock_guard lk(g_lock);
    g_folder = folder;
    for (int slot = 0; slot < kSaveSlots; slot++) {
        read(slot);
        if (g_slots[size_t(slot)].unreadable) continue;  // nothing can be saved there: leave the old values where they are
        take_over_text(slot);
        take_over_settings(slot);
    }
}

int get(int slot, const std::string& key) {
    std::lock_guard lk(g_lock);
    if (!valid(slot)) return 0;
    const auto& values = g_slots[size_t(slot)].values;
    const auto it = values.find(place_of(key));
    return it == values.end() ? 0 : it->second;
}

void set(int slot, const std::map<std::string, int>& values) {
    std::lock_guard lk(g_lock);
    if (!valid(slot)) return;
    for (const auto& [key, value] : values) g_slots[size_t(slot)].values[place_of(key)] = value;
    write(slot);
}

void set(int slot, const std::string& key, int value) { set(slot, std::map<std::string, int>{{key, value}}); }

void clear(int slot) {
    std::lock_guard lk(g_lock);
    if (!valid(slot) || g_slots[size_t(slot)].values.empty()) return;
    g_slots[size_t(slot)].values.clear();
    write(slot);
}

}  // namespace survival_save
