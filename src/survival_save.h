// What Survival keeps for each save slot: the best results, and the Credits and Power Nodes that wait for
// the slot's Story.
//
// They are in the iPad's own file for them, NN_SurvivalSave.sb next to the slot's Story saves (docs/SAVE_FORMAT.md).
// The Android library has no code for that file, so this module reads and writes it.
#pragma once
#include <map>
#include <string>

namespace survival_save {

// `folder` is the one with the game's own saves. Takes over what v1.4.1 and older versions left in port_settings.ini, so
// load the settings first; and the NN_SurvivalSave.ini that development versions wrote for a short time after v1.4.1.
// An older version can be used in between: the better results and all Credits are kept.
void load(const std::string& folder);

// Keys are those of survival_core::best_key, kCredits and kNodes. A missing one is 0. best_time is in milliseconds.
inline constexpr const char* kCredits = "credits";
inline constexpr const char* kNodes = "nodes";
inline constexpr int kMaxWaiting = 999999999;  // of each of the two
int get(int slot, const std::string& key);
// Both save immediately; a failure is logged. Values that belong together go into one call, so that a crash cannot
// leave only some of them in the file.
void set(int slot, const std::map<std::string, int>& values);
void set(int slot, const std::string& key, int value);
void clear(int slot);  // the slot was deleted

}  // namespace survival_save
