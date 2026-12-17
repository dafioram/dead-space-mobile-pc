#include "ng_plus_difficulty.h"

#include <cstdlib>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace ng_plus_difficulty {
namespace {

// Verified Android ARM32 core offsets & entry instruction fingerprints (libDeadSpace.so).
constexpr u32 kStateTransitionOffset = 0x0d1698;
constexpr u32 kStateTransitionWord0 = 0xe92d4ff0;  // push {r4-r11, lr}
constexpr u32 kStateTransitionWord1 = 0xe590504c;  // ldr  r5, [r0, #0x4c]

constexpr u32 kInitLayoutWidgetsOffset = 0x0ce548;
constexpr u32 kInitLayoutWidgetsWord0 = 0xe92d47f0;  // push {r4-r10, lr}
constexpr u32 kInitLayoutWidgetsWord1 = 0xe280a0bc;  // add  r10, r0, #0xbc

constexpr u32 kStartNewGameOffset = 0x209d6c;
constexpr u32 kStartNewGameWord0 = 0xe92d4070;  // push {r4-r6, lr}
constexpr u32 kStartNewGameWord1 = 0xe1a06001;  // mov  r6, r1

constexpr u32 kMainMenuStateOffset = 0x4c;

struct InitWidgetsFrame {
    u32 menu = 0;
    u32 saved_lr = 0;
};

bool g_requested = false;
State g_state{};

u32 g_fn_state_transition = 0;
u32 g_fn_init_layout_widgets = 0;
u32 g_fn_start_new_game = 0;
u32 g_fn_main_menu_set_diff = 0;
u32 g_fn_settings_inst = 0;
u32 g_fn_settings_cur_profile = 0;
u32 g_fn_savegame_get_diff = 0;
u32 g_fn_savegame_set_diff = 0;
u32 g_fn_savegame_has_completed = 0;
u32 g_init_widgets_return_stub = 0;

thread_local std::vector<InitWidgetsFrame> g_init_widgets_frames;

u32 current_save_game() {
    if (!g_fn_settings_inst || !g_fn_settings_cur_profile) return 0;
    const u32 settings = cpu::call(g_fn_settings_inst, {});
    if (!settings) return 0;
    const u32 prof_sp = cpu::call(g_fn_settings_cur_profile, {settings});
    if (!prof_sp || !mem::range_mapped(prof_sp, 4)) return 0;
    return mem::r32(prof_sp);
}

void on_state_transition(cpu::Ctx& c) {
    const u32 target = c.reg(1);

    // Only query SaveGame when entering ContinueCompleted (0x10) or leaving an active NG+ picker.
    bool slot_completed = false;
    Difficulty cur_diff = Difficulty::None;
    u32 save_game = 0;
    if ((!g_state.pending_picker && target == kMenuStateContinueCompleted) ||
        (g_state.pending_picker && target != kMenuStateDifficulty && target != kMenuStateStartNewGame)) {
        save_game = current_save_game();
        if (save_game) {
            slot_completed = (cpu::call(g_fn_savegame_has_completed, {save_game}) & 0xffu) != 0;
            cur_diff = game::difficulty_from_int(static_cast<int>(cpu::call(g_fn_savegame_get_diff, {save_game})));
        }
    }

    const TransitionDecision decision = g_state.on_state_transition(target, slot_completed, cur_diff);
    if (decision.rewrite_target) {
        c.set_reg(1, decision.new_target);
        LOGI("ng-plus-difficulty: opening difficulty selector for New Game+ (previous=%.*s)",
             int(game::difficulty_label(cur_diff).size()), game::difficulty_label(cur_diff).data());
    }
    if (decision.restore_difficulty && save_game) {
        cpu::call(g_fn_savegame_set_diff, {save_game, game::difficulty_index(decision.restored_difficulty)});
        LOGI("ng-plus-difficulty: cancelled; restored slot difficulty to %.*s",
             int(game::difficulty_label(decision.restored_difficulty).size()),
             game::difficulty_label(decision.restored_difficulty).data());
    }
}

void on_init_widgets_enter(cpu::Ctx& c) {
    if (!g_state.pending_picker || !g_state.need_preselect) return;
    const u32 menu = c.reg(0);
    if (!menu || !mem::range_mapped(menu + kMainMenuStateOffset, 4)) return;
    if (mem::r32(menu + kMainMenuStateOffset) != kMenuStateDifficulty) return;
    g_init_widgets_frames.push_back({menu, c.lr()});
    c.set_reg(14, g_init_widgets_return_stub);
}

void on_init_widgets_return(cpu::Ctx& c) {
    if (g_init_widgets_frames.empty()) {
        LOGE("ng-plus-difficulty: LayerMainMenu::initLayoutWidgets return context missing");
        std::abort();
    }
    const InitWidgetsFrame frame = g_init_widgets_frames.back();
    g_init_widgets_frames.pop_back();
    const u32 ret = c.reg(0);

    const u32 menu_state =
        (frame.menu && mem::range_mapped(frame.menu + kMainMenuStateOffset, 4))
            ? mem::r32(frame.menu + kMainMenuStateOffset)
            : 0u;
    const Difficulty preselect = g_state.on_init_widgets_return(menu_state);
    if (preselect != Difficulty::None && frame.menu) {
        cpu::call(g_fn_main_menu_set_diff, {frame.menu, game::difficulty_index(preselect)});
    }

    c.ret(ret);
    c.set_reg(14, frame.saved_lr);
}

void on_start_new_game(cpu::Ctx& c) {
    if (!g_state.consume_force_start_plus()) return;
    c.set_reg(1, 1u);  // isPlus = true
    const u32 save_game = current_save_game();
    const Difficulty chosen =
        save_game ? game::difficulty_from_int(static_cast<int>(cpu::call(g_fn_savegame_get_diff, {save_game})))
                  : Difficulty::None;
    LOGI("ng-plus-difficulty: starting New Game+ on %.*s", int(game::difficulty_label(chosen).size()),
         game::difficulty_label(chosen).data());
}

bool verify_words(u32 rel_offset, u32 w0, u32 w1) {
    const u32 addr = mem::ELF_BASE + rel_offset;
    return mem::range_mapped(addr, 8) && mem::r32(addr) == w0 && mem::r32(addr + 4) == w1;
}

}  // namespace

void set_requested(bool enabled) { g_requested = enabled; }
bool requested() { return g_requested; }

bool install() {
    g_state.reset();
    g_init_widgets_frames.clear();
    if (!g_requested) return true;

    g_fn_state_transition = elf::find("_ZN13LayerMainMenu15stateTransitionENS_5StateE");
    g_fn_init_layout_widgets = elf::find("_ZN13LayerMainMenu17initLayoutWidgetsEv");
    g_fn_start_new_game = elf::find("_ZN11Application12startNewGameEa");
    g_fn_main_menu_set_diff = elf::find("_ZN13LayerMainMenu13setDifficultyEN8SaveGame10DifficultyE");
    g_fn_settings_inst = elf::find("_ZN8Settings11getInstanceEv");
    g_fn_settings_cur_profile = elf::find("_ZNK8Settings17getCurrentProfileEv");
    g_fn_savegame_get_diff = elf::find("_ZNK8SaveGame13getDifficultyEv");
    g_fn_savegame_set_diff = elf::find("_ZN8SaveGame13setDifficultyENS_10DifficultyE");
    g_fn_savegame_has_completed = elf::find("_ZNK8SaveGame20hasGameBeenCompletedEv");

    if (g_fn_state_transition != mem::ELF_BASE + kStateTransitionOffset ||
        g_fn_init_layout_widgets != mem::ELF_BASE + kInitLayoutWidgetsOffset ||
        g_fn_start_new_game != mem::ELF_BASE + kStartNewGameOffset ||
        !g_fn_main_menu_set_diff || !g_fn_settings_inst || !g_fn_settings_cur_profile ||
        !g_fn_savegame_get_diff || !g_fn_savegame_set_diff || !g_fn_savegame_has_completed) {
        return false;
    }

    if (!verify_words(kStateTransitionOffset, kStateTransitionWord0, kStateTransitionWord1) ||
        !verify_words(kInitLayoutWidgetsOffset, kInitLayoutWidgetsWord0, kInitLayoutWidgetsWord1) ||
        !verify_words(kStartNewGameOffset, kStartNewGameWord0, kStartNewGameWord1)) {
        return false;
    }

    if (!g_init_widgets_return_stub) {
        g_init_widgets_return_stub =
            cpu::register_hle("LayerMainMenu::initLayoutWidgets return (ng-plus-difficulty)", on_init_widgets_return);
    }
    if (!g_init_widgets_return_stub) return false;

    if (!cpu::hook_entry(g_fn_state_transition, "LayerMainMenu::stateTransition (ng-plus-difficulty)",
                         on_state_transition) ||
        !cpu::hook_entry(g_fn_init_layout_widgets, "LayerMainMenu::initLayoutWidgets (ng-plus-difficulty)",
                         on_init_widgets_enter) ||
        !cpu::hook_entry(g_fn_start_new_game, "Application::startNewGame (ng-plus-difficulty)", on_start_new_game)) {
        return false;
    }

    LOGI("ng-plus-difficulty: New Game+ difficulty selector unlocked (--unlock-ng-plus-difficulty)");
    return true;
}

}  // namespace ng_plus_difficulty
