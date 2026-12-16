#include <cstdio>
#include <cstdlib>

#include "nightmare_mode.h"

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_difficulty_classification() {
    using nightmare_mode::Difficulty;
    check(!nightmare_mode::is_nightmare(static_cast<int>(Difficulty::None)), "None is not Nightmare");
    check(!nightmare_mode::is_nightmare(static_cast<int>(Difficulty::Normal)), "Normal is not Nightmare");
    check(!nightmare_mode::is_nightmare(static_cast<int>(Difficulty::Hard)), "Hard is not Nightmare");
    check(!nightmare_mode::is_nightmare(static_cast<int>(Difficulty::Soft)), "Soft/Easy is not Nightmare");
    check(nightmare_mode::is_nightmare(static_cast<int>(Difficulty::Nightmare)), "DIFF_NIGHT (3) is Nightmare");
    check(!nightmare_mode::is_nightmare(4), "Out-of-range enum is not Nightmare");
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
    using nightmare_mode::ClickAction;
    using nightmare_mode::Difficulty;
    using nightmare_mode::kMainMenuDifficultyState;

    // First tap selects Nightmare from any other difficulty.
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE",
                                                 static_cast<int>(Difficulty::None)) == ClickAction::SelectNightmare,
          "First tap from None selects Nightmare");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE",
                                                 static_cast<int>(Difficulty::Normal)) == ClickAction::SelectNightmare,
          "First tap from Normal selects Nightmare");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE",
                                                 static_cast<int>(Difficulty::Hard)) == ClickAction::SelectNightmare,
          "First tap from Hard selects Nightmare");

    // Second tap while already on Nightmare confirms via BTN_OK.
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_NIGHTMARE",
                                                 static_cast<int>(Difficulty::Nightmare)) ==
              ClickAction::ConfirmSelection,
          "Second tap while Nightmare selected confirms");

    // Other states or buttons are left to the native menu handler.
    check(nightmare_mode::decide_main_menu_click(0x02u, "BTN_NIGHTMARE", static_cast<int>(Difficulty::Normal)) ==
              ClickAction::Ignore,
          "Wrong menu state is ignored");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_HARD",
                                                 static_cast<int>(Difficulty::Nightmare)) == ClickAction::Ignore,
          "BTN_HARD is left to native handler");
    check(nightmare_mode::decide_main_menu_click(kMainMenuDifficultyState, "BTN_OK",
                                                 static_cast<int>(Difficulty::Nightmare)) == ClickAction::Ignore,
          "BTN_OK is left to native handler");
}

void test_profile_label_override() {
    using nightmare_mode::Difficulty;
    check(nightmare_mode::should_override_profile_label(true, static_cast<int>(Difficulty::Nightmare)),
          "Active Nightmare profile gets label override");
    check(!nightmare_mode::should_override_profile_label(false, static_cast<int>(Difficulty::Nightmare)),
          "Inactive slot does not get label override");
    check(!nightmare_mode::should_override_profile_label(true, static_cast<int>(Difficulty::Hard)),
          "Active Hard profile uses native label");
    check(!nightmare_mode::should_override_profile_label(true, static_cast<int>(Difficulty::Normal)),
          "Active Normal profile uses native label");
}

void test_hard_achievement_credit() {
    using nightmare_mode::Difficulty;
    check(nightmare_mode::should_satisfy_hard_achievement(static_cast<int>(Difficulty::Hard), false, true),
          "Nightmare completion satisfies Hard completion achievement");
    check(!nightmare_mode::should_satisfy_hard_achievement(static_cast<int>(Difficulty::Hard), true, true),
          "Already-completed Hard achievement needs no override");
    check(!nightmare_mode::should_satisfy_hard_achievement(static_cast<int>(Difficulty::Hard), false, false),
          "Uncompleted Nightmare does not satisfy Hard achievement");
    check(!nightmare_mode::should_satisfy_hard_achievement(static_cast<int>(Difficulty::None), false, true),
          "Any-difficulty achievement (-1) needs no override");
    check(!nightmare_mode::should_satisfy_hard_achievement(static_cast<int>(Difficulty::Normal), false, true),
          "Non-Hard requirement needs no override");
}

}  // namespace

int main() {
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
