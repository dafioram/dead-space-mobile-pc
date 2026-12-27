#include "survival_save.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "log.h"
#include "log_path.h"
#include "save_io.h"
#include "settings.h"
#include "survival_mode_core.h"

namespace survival_save {
namespace {

using survival_core::kSaveSlots;

// Credits taken over from port_settings.ini that may still be there too: if the game ends between the two writes, the next
// start must not add them again.
constexpr const char* kMoved = "credits_moved";

struct Slot {
    std::map<std::string, int> values;
    bool unreadable = false;  // there is a file, but it could not be read: do not replace it
};
std::mutex g_lock;
std::string g_folder;
std::array<Slot, kSaveSlots> g_slots;

std::filesystem::path file_of(int slot) {
    return save_io::utf8_path(g_folder) / ("0" + std::to_string(slot) + "_SurvivalSave.ini");
}

void read(int slot) {
    Slot& s = g_slots[size_t(slot)];
    s = {};
    const auto path = file_of(slot);
    std::error_code error;
    if (!std::filesystem::exists(path, error) && !error) return;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key, equals;
        int value = 0;
        if (in >> key >> equals >> value && equals == "=" && key[0] != '#') s.values[key] = value;
    }
    s.unreadable = !f.is_open() || f.bad();
    if (s.unreadable) LOGE("[save-io] Survival save read FAILED path=%s; it is left alone", logging::display_path(save_io::path_utf8(path)).c_str());
}

bool write(int slot) {
    const Slot& s = g_slots[size_t(slot)];
    if (g_folder.empty()) return true;
    if (s.unreadable) return false;
    std::error_code error;
    std::filesystem::create_directories(save_io::utf8_path(g_folder), error);  // (atomic_text reports it if this fails)
    std::ostringstream f;
    f << "# Dead Space PC: Survival results, Credits and Power Nodes of save slot " << slot + 1 << "\n";
    for (const auto& [k, v] : s.values) f << k << " = " << v << "\n";
    return save_io::atomic_text(file_of(slot), f.str());
}

void take_over(int slot) {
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
                s.values[key] = std::max(s.values[key], old);
            }
    if (!found) {
        s.values.erase(kMoved);
        return;
    }
    if (credits > 0 && s.values[kMoved] != credits) {
        s.values[kCredits] = int(std::min<long long>(kMaxWaiting, (long long)s.values[kCredits] + credits));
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
    for (int slot = 0; slot < kSaveSlots; slot++) read(slot), take_over(slot);
}

int get(int slot, const std::string& key) {
    std::lock_guard lk(g_lock);
    if (!valid(slot)) return 0;
    const auto& values = g_slots[size_t(slot)].values;
    const auto it = values.find(key);
    return it == values.end() ? 0 : it->second;
}

void set(int slot, const std::map<std::string, int>& values) {
    std::lock_guard lk(g_lock);
    if (!valid(slot)) return;
    for (const auto& [key, value] : values) g_slots[size_t(slot)].values[key] = value;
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
