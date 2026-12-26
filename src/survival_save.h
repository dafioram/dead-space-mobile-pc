// What Survival keeps for each save slot: the best results, and the Credits that wait for the slot's Story.
//
// The iPad keeps them in NN_SurvivalSave.sb next to the slot's Story saves. The Android library has no code for that
// file, so until the port writes it itself, they are in NN_SurvivalSave.ini, as text. Only this module knows.
#pragma once
#include <string>

namespace survival_save {

// `folder` is the one with the game's own saves. Takes over what v1.4.1 and older versions left in port_settings.ini, so
// load the settings first. An older version can be used in between: the better results and all Credits are kept.
void load(const std::string& folder);

// Keys are those of survival_core::best_key, and kCredits. A missing one is 0.
inline constexpr const char* kCredits = "credits";
inline constexpr int kMaxCredits = 999999999;
int get(int slot, const std::string& key);
void set(int slot, const std::string& key, int value);  // saves immediately; a failure is logged
void clear(int slot);                                   // the slot was deleted

}  // namespace survival_save
