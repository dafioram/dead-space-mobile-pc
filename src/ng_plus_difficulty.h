// Optional New Game+ difficulty selector (unlock_ng_plus_difficulty = 1 in port_settings.ini, or
// --unlock-ng-plus-difficulty for one run).
//
// In retail Dead Space Mobile, starting New Game+ from a completed profile slot
// transitions straight into LayerMainMenu state 0x10 (ContinueCompleted) and
// locks the new playthrough to the slot's previous difficulty. When enabled, this
// module redirects that transition through UI_DIFFICULTY (0x0a), pre-selects the
// slot's existing difficulty, restores it if the player backs out, and forces
// Application::startNewGame(true) when the player confirms.
#pragma once

#include <cstdint>

#include "difficulty.h"

namespace ng_plus_difficulty {

using game::Difficulty;

// LayerMainMenu::State values (verified in libDeadSpace.so).
constexpr std::uint32_t kMenuStateDifficulty = 0x0au;
constexpr std::uint32_t kMenuStateStartNewGame = 0x0fu;
constexpr std::uint32_t kMenuStateContinueCompleted = 0x10u;

struct TransitionDecision {
    bool rewrite_target = false;
    std::uint32_t new_target = 0;
    bool restore_difficulty = false;
    Difficulty restored_difficulty = Difficulty::None;
};

struct State {
    bool pending_picker = false;
    bool need_preselect = false;
    bool force_next_start_plus = false;
    Difficulty saved_difficulty = Difficulty::None;

    void reset() {
        pending_picker = false;
        need_preselect = false;
        force_next_start_plus = false;
        saved_difficulty = Difficulty::None;
    }

    // Evaluate LayerMainMenu::stateTransition(menu, target).
    TransitionDecision on_state_transition(std::uint32_t target, bool slot_completed, Difficulty current_diff) {
        TransitionDecision out{};

        // Entering New Game+ on a completed slot: save original difficulty and route to UI_DIFFICULTY.
        if (!pending_picker && target == kMenuStateContinueCompleted && slot_completed) {
            pending_picker = true;
            need_preselect = true;
            force_next_start_plus = false;
            saved_difficulty = current_diff;
            out.rewrite_target = true;
            out.new_target = kMenuStateDifficulty;
            return out;
        }

        if (pending_picker) {
            if (target == kMenuStateDifficulty) {
                return out;
            }
            if (target == kMenuStateStartNewGame) {
                // Player confirmed a difficulty via BTN_OK / double-tap: keep chosen difficulty,
                // let 0x0f fade out UI_DIFFICULTY naturally, and force isPlus=true on startNewGame.
                pending_picker = false;
                need_preselect = false;
                saved_difficulty = Difficulty::None;
                force_next_start_plus = true;
                return out;
            }
            // Player backed out (e.g. Profile or PlayModeSelect) or transitioned elsewhere:
            // restore the completed slot's original difficulty because clicking buttons mutates SaveGame immediately.
            out.restore_difficulty = (saved_difficulty != Difficulty::None);
            out.restored_difficulty = saved_difficulty;
            pending_picker = false;
            need_preselect = false;
            force_next_start_plus = false;
            saved_difficulty = Difficulty::None;
            return out;
        }

        // If a confirmed NG+ fade was somehow aborted back to another menu state before startNewGame ran, disarm.
        if (force_next_start_plus && target != kMenuStateStartNewGame && target != kMenuStateContinueCompleted) {
            force_next_start_plus = false;
        }
        return out;
    }

    // Evaluate post-return of LayerMainMenu::initLayoutWidgets().
    // Returns the difficulty to pre-select on UI_DIFFICULTY, or Difficulty::None if no override is needed.
    Difficulty on_init_widgets_return(std::uint32_t menu_state) {
        if (!pending_picker || !need_preselect || menu_state != kMenuStateDifficulty) return Difficulty::None;
        need_preselect = false;
        return saved_difficulty;
    }

    // Evaluate Application::startNewGame(bool isPlus).
    // Returns true if the caller should force isPlus = true.
    bool consume_force_start_plus() {
        if (!force_next_start_plus) return false;
        force_next_start_plus = false;
        return true;
    }
};

// port_settings.ini key; seeded as 0 (off) so that players can find and change it.
inline constexpr const char* kSettingKey = "unlock_ng_plus_difficulty";
inline constexpr int kSettingDefault = 0;

// The command-line flag turns the selector on for one run whatever the setting says; without it the setting
// decides. The flag is never written back.
constexpr bool resolve_requested(bool cli_flag, int setting) { return cli_flag || setting != 0; }

void set_requested(bool enabled);
bool requested();

// Installs the main-menu and Application::startNewGame hooks when the selector was
// requested. Returns true immediately (without touching guest code) when not requested.
bool install();

}  // namespace ng_plus_difficulty
