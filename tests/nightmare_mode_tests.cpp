#include <cstdio>
#include <cstdlib>

#include "difficulty.h"
#include "nightmare_mode.h"

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_difficulty_names_and_mappings() {
    using game::Difficulty;
    check(game::difficulty_from_int(-1) == Difficulty::None, "-1 maps to None");
    check(game::difficulty_from_int(0) == Difficulty::Normal, "0 maps to Normal");
    check(game::difficulty_from_int(1) == Difficulty::Hard, "1 maps to Hard");
    check(game::difficulty_from_int(2) == Difficulty::Easy, "2 maps to Easy");
    check(game::difficulty_from_int(3) == Difficulty::Nightmare, "3 maps to Nightmare");
    check(game::difficulty_from_int(4) == Difficulty::None, "4 maps to None");

    check(!game::is_valid_difficulty(-1), "-1 is not a playable difficulty");
    check(game::is_valid_difficulty(0), "0 (Normal) is valid");
    check(game::is_valid_difficulty(1), "1 (Hard) is valid");
    check(game::is_valid_difficulty(2), "2 (Easy) is valid");
    check(game::is_valid_difficulty(3), "3 (Nightmare) is valid");
    check(!game::is_valid_difficulty(4), "4 is out of range");

    check(game::difficulty_label(Difficulty::Easy) == "Easy", "Easy label");
    check(game::difficulty_label(Difficulty::Normal) == "Medium", "Normal label is Medium");
    check(game::difficulty_label(Difficulty::Hard) == "Hard", "Hard label");
    check(game::difficulty_label(Difficulty::Nightmare) == "Nightmare", "Nightmare label");
    check(game::difficulty_label(Difficulty::None) == "None", "None label");

    check(game::difficulty_save_string(Difficulty::Easy) == "SOFT", "Easy save string is SOFT");
    check(game::difficulty_save_string(Difficulty::Normal) == "NORMAL", "Normal save string");
    check(game::difficulty_save_string(Difficulty::Hard) == "HARD", "Hard save string");
    check(game::difficulty_save_string(Difficulty::Nightmare) == "DIFF_NIGHT", "Nightmare save string");
    check(game::difficulty_save_string(Difficulty::None) == "NONE", "None save string");

    check(game::difficulty_string_id(Difficulty::Easy) == "EASY", "Easy string id");
    check(game::difficulty_string_id(Difficulty::Normal) == "NORMAL", "Normal string id");
    check(game::difficulty_string_id(Difficulty::Hard) == "HARD", "Hard string id");
    check(game::difficulty_string_id(Difficulty::Nightmare) == "DIFF_NIGHT", "Nightmare string id");

    check(game::difficulty_from_save_string("SOFT") == Difficulty::Easy, "Parse SOFT");
    check(game::difficulty_from_save_string("NORMAL") == Difficulty::Normal, "Parse NORMAL");
    check(game::difficulty_from_save_string("HARD") == Difficulty::Hard, "Parse HARD");
    check(game::difficulty_from_save_string("DIFF_NIGHT") == Difficulty::Nightmare, "Parse DIFF_NIGHT");
    check(game::difficulty_from_save_string("NONE") == Difficulty::None, "Parse NONE");
    check(game::difficulty_from_save_string("INVALID") == Difficulty::None, "Parse unknown string");
}

void test_difficulty_classification() {
    using game::Difficulty;
    check(!nightmare_mode::is_nightmare(Difficulty::None), "None is not Nightmare");
    check(!nightmare_mode::is_nightmare(Difficulty::Normal), "Normal is not Nightmare");
    check(!nightmare_mode::is_nightmare(Difficulty::Hard), "Hard is not Nightmare");
    check(!nightmare_mode::is_nightmare(Difficulty::Easy), "Easy is not Nightmare");
    check(nightmare_mode::is_nightmare(Difficulty::Nightmare), "Nightmare is Nightmare");
}

void test_nightmare_button_match() {
    check(nightmare_mode::is_nightmare_button("UI_DIFFICULTY", "BTN_NIGHTMARE"),
          "UI_DIFFICULTY + BTN_NIGHTMARE matches");
    check(!nightmare_mode::is_nightmare_button("UI_DIFFICULTY2", "BTN_NIGHTMARE"),
          "UI_DIFFICULTY2 does not match");
    check(!nightmare_mode::is_nightmare_button("UI_DIFFICULTY", "BTN_HARD"),
          "BTN_HARD does not match Nightmare button");
    check(!nightmare_mode::is_nightmare_button("UI_MAIN", "BTN_NIGHTMARE"),
          "Unrelated layout does not match");
}

void test_main_menu_click_decisions() {
    using game::Difficulty;
    using nightmare_mode::ClickAction;
    using nightmare_mode::kMainMenuDifficultyState;

    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE", Difficulty::None) ==
              ClickAction::SelectNightmare,
          "First tap from None selects Nightmare");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE", Difficulty::Normal) ==
              ClickAction::SelectNightmare,
          "First tap from Normal selects Nightmare");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE", Difficulty::Hard) ==
              ClickAction::SelectNightmare,
          "First tap from Hard selects Nightmare");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE", Difficulty::Nightmare) ==
              ClickAction::ConfirmSelection,
          "Second tap while Nightmare selected confirms");

    check(nightmare_mode::decide_main_menu_click(0x02u, "BTN_NIGHTMARE", Difficulty::Normal) == ClickAction::Ignore,
          "Wrong menu state is ignored");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_HARD", Difficulty::Nightmare) ==
              ClickAction::Ignore,
          "BTN_HARD is left to native handler");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_OK", Difficulty::Nightmare) ==
              ClickAction::Ignore,
          "BTN_OK is left to native handler");
}

void test_profile_label_override() {
    using game::Difficulty;
    check(nightmare_mode::should_override_profile_label(true, Difficulty::Nightmare),
          "Active Nightmare profile gets label override");
    check(!nightmare_mode::should_override_profile_label(false, Difficulty::Nightmare),
          "Inactive slot does not get label override");
    check(!nightmare_mode::should_override_profile_label(true, Difficulty::Hard),
          "Active Hard profile uses native label");
    check(!nightmare_mode::should_override_profile_label(true, Difficulty::Normal),
          "Active Normal profile uses native label");
}

void test_hard_achievement_credit() {
    using game::Difficulty;
    check(nightmare_mode::should_satisfy_hard_achievement(Difficulty::Hard, false, true),
          "Nightmare completion satisfies Hard completion achievement");
    check(!nightmare_mode::should_satisfy_hard_achievement(Difficulty::Hard, true, true),
          "Already-completed Hard achievement needs no override");
    check(!nightmare_mode::should_satisfy_hard_achievement(Difficulty::Hard, false, false),
          "Uncompleted Nightmare does not satisfy Hard achievement");
    check(!nightmare_mode::should_satisfy_hard_achievement(Difficulty::None, false, true),
          "Any-difficulty achievement (None) needs no override");
    check(!nightmare_mode::should_satisfy_hard_achievement(Difficulty::Normal, false, true),
          "Non-Hard requirement needs no override");
}

}  // namespace

int main() {
    test_difficulty_names_and_mappings();
    test_difficulty_classification();
    test_nightmare_button_match();
    test_main_menu_click_decisions();
    test_profile_label_override();
    test_hard_achievement_credit();
    if (g_failures != 0) {
        std::fprintf(stderr, "nightmare_mode_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("nightmare_mode_tests: all passed\n");
    return EXIT_SUCCESS;
}
