#include "ng_plus_difficulty.h"

#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace {

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}

constexpr u32 kStateTransitionAddr = mem::ELF_BASE + 0x0d1698u;
constexpr u32 kInitLayoutWidgetsAddr = mem::ELF_BASE + 0x0ce548u;
constexpr u32 kStartNewGameAddr = mem::ELF_BASE + 0x209d6cu;
constexpr u32 kMainMenuSetDiffAddr = mem::ELF_BASE + 0x0cb6b8u;
constexpr u32 kSettingsInstAddr = mem::ELF_BASE + 0x1bb50cu;
constexpr u32 kSettingsCurProfileAddr = mem::ELF_BASE + 0x1b7b30u;
constexpr u32 kSaveGameGetDiffAddr = mem::ELF_BASE + 0x1afbccu;
constexpr u32 kSaveGameSetDiffAddr = mem::ELF_BASE + 0x1b0d3cu;
constexpr u32 kSaveGameHasCompletedAddr = mem::ELF_BASE + 0x1aea1cu;

constexpr u32 kFakeReturnStubAddr = 0x70002000u;
constexpr u32 kFakeDataBase = mem::ELF_BASE + 0x300000u;
constexpr u32 kFakeMenuPtr = kFakeDataBase + 0x100u;
constexpr u32 kFakeSettingsPtr = kFakeDataBase + 0x200u;
constexpr u32 kFakeProfileSpPtr = kFakeDataBase + 0x240u;
constexpr u32 kFakeSaveGamePtr = kFakeDataBase + 0x300u;
constexpr u32 kFakeAppPtr = kFakeDataBase + 0x400u;

std::map<std::string, u32> g_symbols;
std::map<u32, cpu::HleFn> g_hooks;
cpu::HleFn g_return_fn = nullptr;
bool g_allow_hook = true;

bool g_slot_completed = false;
game::Difficulty g_save_diff = game::Difficulty::Normal;
std::vector<game::Difficulty> g_menu_set_diff_calls;
std::vector<game::Difficulty> g_save_set_diff_calls;

struct FakeCpu {
    u32 regs[16]{};
};

}  // namespace

namespace logging {
bool g_verbose = false;
void write(char, const char*, ...) {}
}  // namespace logging

namespace elf {
u32 find(const std::string& name) {
    auto it = g_symbols.find(name);
    return it == g_symbols.end() ? 0 : it->second;
}
}  // namespace elf

namespace cpu {
u32 Ctx::reg(int i) const { return reinterpret_cast<const FakeCpu*>(c)->regs[i]; }
void Ctx::set_reg(int i, u32 v) { reinterpret_cast<FakeCpu*>(c)->regs[i] = v; }

u32 register_hle(const std::string&, HleFn fn) {
    g_return_fn = fn;
    return kFakeReturnStubAddr;
}

bool hook_entry(u32 addr, const std::string&, HleFn fn) {
    if (!g_allow_hook) return false;
    g_hooks[addr] = fn;
    return true;
}

u32 call(u32 fn, std::initializer_list<u32> args) {
    std::vector<u32> a(args);
    if (fn == kSettingsInstAddr) return kFakeSettingsPtr;
    if (fn == kSettingsCurProfileAddr) {
        require(a.size() == 1 && a[0] == kFakeSettingsPtr, "getCurrentProfile takes Settings*");
        return kFakeProfileSpPtr;
    }
    if (fn == kSaveGameHasCompletedAddr) {
        require(a.size() == 1 && a[0] == kFakeSaveGamePtr, "hasGameBeenCompleted takes SaveGame*");
        return g_slot_completed ? 1u : 0u;
    }
    if (fn == kSaveGameGetDiffAddr) {
        require(a.size() == 1 && a[0] == kFakeSaveGamePtr, "getDifficulty takes SaveGame*");
        return game::difficulty_index(g_save_diff);
    }
    if (fn == kSaveGameSetDiffAddr) {
        require(a.size() == 2 && a[0] == kFakeSaveGamePtr, "SaveGame::setDifficulty takes (SaveGame*, diff)");
        g_save_diff = game::difficulty_from_int(static_cast<int>(a[1]));
        g_save_set_diff_calls.push_back(g_save_diff);
        return 0;
    }
    if (fn == kMainMenuSetDiffAddr) {
        require(a.size() == 2 && a[0] == kFakeMenuPtr, "LayerMainMenu::setDifficulty takes (menu*, diff)");
        g_save_diff = game::difficulty_from_int(static_cast<int>(a[1]));
        g_menu_set_diff_calls.push_back(g_save_diff);
        return 0;
    }
    throw std::runtime_error("unexpected guest call");
}
}  // namespace cpu

namespace {

void seed_valid_binary() {
    g_symbols = {
        {"_ZN13LayerMainMenu15stateTransitionENS_5StateE", kStateTransitionAddr},
        {"_ZN13LayerMainMenu17initLayoutWidgetsEv", kInitLayoutWidgetsAddr},
        {"_ZN11Application12startNewGameEa", kStartNewGameAddr},
        {"_ZN13LayerMainMenu13setDifficultyEN8SaveGame10DifficultyE", kMainMenuSetDiffAddr},
        {"_ZN8Settings11getInstanceEv", kSettingsInstAddr},
        {"_ZNK8Settings17getCurrentProfileEv", kSettingsCurProfileAddr},
        {"_ZNK8SaveGame13getDifficultyEv", kSaveGameGetDiffAddr},
        {"_ZN8SaveGame13setDifficultyENS_10DifficultyE", kSaveGameSetDiffAddr},
        {"_ZNK8SaveGame20hasGameBeenCompletedEv", kSaveGameHasCompletedAddr},
    };
    mem::w32(kStateTransitionAddr, 0xe92d4ff0u);
    mem::w32(kStateTransitionAddr + 4, 0xe590504cu);
    mem::w32(kInitLayoutWidgetsAddr, 0xe92d47f0u);
    mem::w32(kInitLayoutWidgetsAddr + 4, 0xe280a0bcu);
    mem::w32(kStartNewGameAddr, 0xe92d4070u);
    mem::w32(kStartNewGameAddr + 4, 0xe1a06001u);

    mem::w32(kFakeProfileSpPtr, kFakeSaveGamePtr);
    mem::w32(kFakeMenuPtr + 0x4c, 0x08u);

    g_hooks.clear();
    g_allow_hook = true;
    g_slot_completed = true;
    g_save_diff = game::Difficulty::Hard;
    g_menu_set_diff_calls.clear();
    g_save_set_diff_calls.clear();
}

u32 sim_state_transition(u32 target) {
    FakeCpu cpu_state{};
    cpu_state.regs[0] = kFakeMenuPtr;
    cpu_state.regs[1] = target;
    cpu::Ctx ctx{reinterpret_cast<cpu::Cpu*>(&cpu_state)};
    g_hooks.at(kStateTransitionAddr)(ctx);
    const u32 effective = cpu_state.regs[1];
    mem::w32(kFakeMenuPtr + 0x4c, effective);
    return effective;
}

void sim_init_layout_widgets(u32 original_lr) {
    FakeCpu cpu_state{};
    cpu_state.regs[0] = kFakeMenuPtr;
    cpu_state.regs[14] = original_lr;
    cpu::Ctx ctx{reinterpret_cast<cpu::Cpu*>(&cpu_state)};
    g_hooks.at(kInitLayoutWidgetsAddr)(ctx);
    const u32 post_enter_lr = cpu_state.regs[14];
    // Simulate vanilla initLayoutWidgets resetting selection to Normal in Difficulty state.
    if (mem::r32(kFakeMenuPtr + 0x4c) == ng_plus_difficulty::kMenuStateDifficulty) {
        g_save_diff = game::Difficulty::Normal;
    }
    cpu_state.regs[0] = 0x1234u;
    if (post_enter_lr == kFakeReturnStubAddr) {
        g_return_fn(ctx);
    }
    require(cpu_state.regs[0] == 0x1234u, "initLayoutWidgets return r0 must be preserved");
    require(cpu_state.regs[14] == original_lr, "initLayoutWidgets return lr must be restored");
}

u32 sim_start_new_game(u32 is_plus_arg) {
    FakeCpu cpu_state{};
    cpu_state.regs[0] = kFakeAppPtr;
    cpu_state.regs[1] = is_plus_arg;
    cpu::Ctx ctx{reinterpret_cast<cpu::Cpu*>(&cpu_state)};
    g_hooks.at(kStartNewGameAddr)(ctx);
    return cpu_state.regs[1];
}

void test_state_machine_pure() {
    using game::Difficulty;
    using ng_plus_difficulty::kMenuStateContinueCompleted;
    using ng_plus_difficulty::kMenuStateDifficulty;
    using ng_plus_difficulty::kMenuStateStartNewGame;

    ng_plus_difficulty::State st;

    // Non-completed slot is ignored even on 0x10.
    auto d = st.on_state_transition(kMenuStateContinueCompleted, false, Difficulty::Normal);
    require(!d.rewrite_target && !d.restore_difficulty && !st.pending_picker,
            "uncompleted slot does not redirect");

    // Completed slot on 0x10 redirects to Difficulty and remembers previous difficulty.
    d = st.on_state_transition(kMenuStateContinueCompleted, true, Difficulty::Easy);
    require(d.rewrite_target && d.new_target == kMenuStateDifficulty && !d.restore_difficulty,
            "completed slot redirects 0x10 -> 0x0a");
    require(st.pending_picker && st.need_preselect && st.saved_difficulty == Difficulty::Easy,
            "state tracks pending NG+ picker and saved difficulty");

    // Wrong menu state does not consume preselect.
    require(st.on_init_widgets_return(0x08u) == Difficulty::None, "non-Difficulty state returns None");
    require(st.need_preselect, "need_preselect stays armed until Difficulty state");

    // Difficulty state consumes preselect once.
    require(st.on_init_widgets_return(kMenuStateDifficulty) == Difficulty::Easy, "returns saved Easy difficulty");
    require(st.on_init_widgets_return(kMenuStateDifficulty) == Difficulty::None, "preselect is one-shot");

    // Confirming via 0x0f arms force_next_start_plus without rewriting target.
    d = st.on_state_transition(kMenuStateStartNewGame, true, Difficulty::Nightmare);
    require(!d.rewrite_target && !d.restore_difficulty && !st.pending_picker && st.force_next_start_plus,
            "confirm arms force_next_start_plus");
    require(st.consume_force_start_plus(), "consume_force_start_plus fires once");
    require(!st.consume_force_start_plus(), "consume_force_start_plus does not fire twice");

    // Backing out (0x14 Profile / 0x0b PlayModeSelect) restores saved difficulty and disarms NG+.
    d = st.on_state_transition(kMenuStateContinueCompleted, true, Difficulty::Hard);
    require(d.rewrite_target && d.new_target == kMenuStateDifficulty, "second NG+ attempt redirects");
    d = st.on_state_transition(0x14u, true, Difficulty::Easy);
    require(!d.rewrite_target && d.restore_difficulty && d.restored_difficulty == Difficulty::Hard,
            "back-out requests restore of original Hard difficulty");
    require(!st.pending_picker && !st.force_next_start_plus, "back-out clears pending flags");
    require(!st.consume_force_start_plus(), "subsequent normal New Game is not forced to NG+");

    // Aborting a confirmed fade back to Profile disarms force_next_start_plus.
    st.on_state_transition(kMenuStateContinueCompleted, true, Difficulty::Normal);
    st.on_state_transition(kMenuStateStartNewGame, true, Difficulty::Hard);
    require(st.force_next_start_plus, "force armed");
    st.on_state_transition(0x08u, true, Difficulty::Hard);
    require(!st.force_next_start_plus, "unexpected menu transition disarms stale force_next_start_plus");
}

void test_setting_and_flag_precedence() {
    using ng_plus_difficulty::resolve_requested;
    require(!resolve_requested(false, ng_plus_difficulty::kSettingDefault), "off by default");
    require(resolve_requested(false, 1), "unlock_ng_plus_difficulty = 1 turns it on without the flag");
    require(resolve_requested(true, 0), "the flag turns it on for a run even when the setting is 0");
    require(resolve_requested(true, 1), "both on");
    require(resolve_requested(false, 2), "any non-zero value counts as on");
}

void test_disabled_by_default() {
    seed_valid_binary();
    ng_plus_difficulty::set_requested(false);
    require(ng_plus_difficulty::install(), "install returns true when flag not set");
    require(g_hooks.empty(), "no hooks installed when --unlock-ng-plus-difficulty is off");
}

void test_validation_rejects_mismatch() {
    seed_valid_binary();
    ng_plus_difficulty::set_requested(true);
    mem::w32(kStateTransitionAddr, 0xe1a00000u);
    require(!ng_plus_difficulty::install(), "rejects mismatched stateTransition prologue");
    require(g_hooks.empty(), "no hooks installed on prologue mismatch");

    seed_valid_binary();
    g_symbols.erase("_ZN11Application12startNewGameEa");
    require(!ng_plus_difficulty::install(), "rejects missing startNewGame symbol");
    require(g_hooks.empty(), "no hooks installed on missing symbol");
}

void test_runtime_confirm_and_cancel_flows() {
    seed_valid_binary();
    ng_plus_difficulty::set_requested(true);
    require(ng_plus_difficulty::install(), "install succeeds on matching binary");
    require(g_hooks.size() == 3, "three hooks registered");

    // Flow 1: Completed Hard slot -> NG+ -> pre-selects Hard -> player picks Nightmare -> confirms -> isPlus=1.
    g_slot_completed = true;
    g_save_diff = game::Difficulty::Hard;
    require(sim_state_transition(ng_plus_difficulty::kMenuStateContinueCompleted) ==
                ng_plus_difficulty::kMenuStateDifficulty,
            "0x10 redirected to UI_DIFFICULTY");
    sim_init_layout_widgets(0x100d4000u);
    require(g_menu_set_diff_calls.size() == 1 && g_menu_set_diff_calls[0] == game::Difficulty::Hard,
            "initLayoutWidgets post-hook pre-selected Hard");
    require(g_save_diff == game::Difficulty::Hard, "SaveGame holds pre-selected Hard");

    // Player selects Nightmare in UI_DIFFICULTY, then confirms via BTN_OK (0x0f).
    g_save_diff = game::Difficulty::Nightmare;
    require(sim_state_transition(ng_plus_difficulty::kMenuStateStartNewGame) ==
                ng_plus_difficulty::kMenuStateStartNewGame,
            "0x0f proceeds naturally to fade out UI_DIFFICULTY");
    require(sim_start_new_game(0u) == 1u, "Application::startNewGame forced isPlus=true for NG+");
    require(g_save_diff == game::Difficulty::Nightmare, "selected Nightmare difficulty preserved");

    // Flow 2: Normal new game on an empty slot stays isPlus=0.
    g_slot_completed = false;
    g_save_diff = game::Difficulty::Normal;
    g_menu_set_diff_calls.clear();
    require(sim_state_transition(ng_plus_difficulty::kMenuStateDifficulty) == ng_plus_difficulty::kMenuStateDifficulty,
            "normal new game opens UI_DIFFICULTY unchanged");
    sim_init_layout_widgets(0x100d4010u);
    require(g_menu_set_diff_calls.empty(), "no pre-select override on normal new game");
    require(sim_state_transition(ng_plus_difficulty::kMenuStateStartNewGame) ==
                ng_plus_difficulty::kMenuStateStartNewGame,
            "normal new game confirms unchanged");
    require(sim_start_new_game(0u) == 0u, "normal new game keeps isPlus=false");

    // Flow 3: Completed Nightmare slot -> NG+ -> player clicks Easy -> presses Back (0x14) -> restored to Nightmare.
    g_slot_completed = true;
    g_save_diff = game::Difficulty::Nightmare;
    g_menu_set_diff_calls.clear();
    g_save_set_diff_calls.clear();
    require(sim_state_transition(ng_plus_difficulty::kMenuStateContinueCompleted) ==
                ng_plus_difficulty::kMenuStateDifficulty,
            "completed Nightmare slot redirects to UI_DIFFICULTY");
    sim_init_layout_widgets(0x100d4020u);
    require(g_menu_set_diff_calls.size() == 1 && g_menu_set_diff_calls[0] == game::Difficulty::Nightmare,
            "pre-selected Nightmare");
    g_save_diff = game::Difficulty::Easy;  // simulates clicking Easy before backing out
    require(sim_state_transition(0x14u) == 0x14u, "back transition proceeds to Profile");
    require(g_save_set_diff_calls.size() == 1 && g_save_set_diff_calls[0] == game::Difficulty::Nightmare,
            "backing out restored SaveGame difficulty to Nightmare");
    require(g_save_diff == game::Difficulty::Nightmare, "SaveGame difficulty matches restored Nightmare");
    require(sim_start_new_game(0u) == 0u, "backing out did not leave isPlus armed");
}

}  // namespace

int main() {
    try {
        require(mem::init(), "mem::init");
        mem::commit(kStateTransitionAddr & ~0xFFFu, 0x1000u);
        mem::commit(kInitLayoutWidgetsAddr & ~0xFFFu, 0x1000u);
        mem::commit(kStartNewGameAddr & ~0xFFFu, 0x1000u);
        mem::commit(kFakeDataBase, 0x1000u);
        test_state_machine_pure();
        test_setting_and_flag_precedence();
        test_disabled_by_default();
        test_validation_rejects_mismatch();
        test_runtime_confirm_and_cancel_flows();
        std::cout << "ng_plus_difficulty_tests: ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
