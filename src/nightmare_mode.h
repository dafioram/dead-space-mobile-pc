// Exposes the game's built-in Nightmare difficulty (SaveGame::Difficulty::DIFF_NIGHT = 3)
// in UI_DIFFICULTY alongside Hard once Hard is unlocked (campaign completion or --unlock-hard).
//
// In the shipped Android library:
// - Gameplay logic (1.75x incoming damage, disabled auto health regen, Hard store/drop/stasis
//   tuning), save serialization ("DIFF_NIGHT"), localized strings ("DIFF_NIGHT" -> "Nightmare",
//   "UNLOCK_NEWGAME+_NIGHTMARE"), and the 4th UI_DIFFICULTY button ("BTN_NIGHTMARE") already exist.
// - LayerMainMenu::setLayout hides BTN_NIGHTMARE and shifts the other 3 buttons via a one-time
//   static flag; LayoutWidget::getLayoutWidget omits BTN_NIGHTMARE; LayerMainMenu::onStringIdEvent
//   does not dispatch BTN_NIGHTMARE; setDifficulty omits BTN_NIGHTMARE selection state;
//   ProfileButton::setVisuals omits the difficulty == 3 label; and LevelCompleteLogic::execute
//   only checks difficulty index 1 for COMPLETE_GAME_HARD.
#pragma once

#include <cstdint>
#include <string_view>

namespace nightmare_mode {

enum class Difficulty : int {
    None = -1,
    Normal = 0,
    Hard = 1,
    Soft = 2,
    Nightmare = 3,
};

constexpr std::uint32_t kMainMenuDifficultyState = 0x0au;
constexpr std::string_view kDifficultyLayoutId = "UI_DIFFICULTY";
constexpr std::string_view kNightmareButtonId = "BTN_NIGHTMARE";
constexpr std::string_view kNightmareStringId = "DIFF_NIGHT";
constexpr std::string_view kOkButtonId = "BTN_OK";

enum class ClickAction {
    Ignore,
    SelectNightmare,
    ConfirmSelection,
};

constexpr bool is_nightmare(int difficulty) {
    return difficulty == static_cast<int>(Difficulty::Nightmare);
}

constexpr bool is_nightmare_button(std::string_view layout_id, std::string_view entity_id) {
    return layout_id == kDifficultyLayoutId && entity_id == kNightmareButtonId;
}

constexpr ClickAction decide_main_menu_click(std::uint32_t menu_state, std::string_view event_id,
                                             int current_difficulty) {
    if (menu_state != kMainMenuDifficultyState || event_id != kNightmareButtonId)
        return ClickAction::Ignore;
    return is_nightmare(current_difficulty) ? ClickAction::ConfirmSelection : ClickAction::SelectNightmare;
}

constexpr bool should_override_profile_label(bool active_profile, int difficulty) {
    return active_profile && is_nightmare(difficulty);
}

constexpr bool should_satisfy_hard_achievement(int required_difficulty, bool hard_completed,
                                               bool nightmare_completed) {
    return required_difficulty == static_cast<int>(Difficulty::Hard) && !hard_completed && nightmare_completed;
}

// Installs Nightmare UI, profile-label, and achievement hooks for the verified Android ARM32 core.
// Returns false without patching if the loaded library does not match the expected symbols/opcodes.
bool install();

}  // namespace nightmare_mode
