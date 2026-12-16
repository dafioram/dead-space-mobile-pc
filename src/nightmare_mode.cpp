#include "nightmare_mode.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "log.h"
#include "memory.h"

namespace nightmare_mode {
namespace {

// Verified Android ARM32 core offsets & instruction fingerprints (libDeadSpace.so).
constexpr u32 kMainMenuHideNightmareCheckOffset = 0x0d0948;
constexpr u32 kMainMenuHideNightmareWord0 = 0xe59f3114;  // ldr   r3, [pc, #0x114]
constexpr u32 kMainMenuHideNightmareWord1 = 0xe08f3003;  // add   r3, pc, r3
constexpr u32 kMainMenuHideNightmareWord2 = 0xe1d360d0;  // ldrsb r6, [r3]
constexpr u32 kMainMenuHideNightmareWord3 = 0xe3560000;  // cmp   r6, #0
constexpr u32 kMainMenuHideNightmareFlagOffset = 0x499c50;

constexpr u32 kGetLayoutWidgetOffset = 0x0f6774;
constexpr u32 kGetLayoutWidgetWord0 = 0xe92d45f0;
constexpr u32 kGetLayoutWidgetWord1 = 0xe1a05000;

constexpr u32 kMainMenuOnStringIdOffset = 0x0d2860;
constexpr u32 kMainMenuOnStringIdWord0 = 0xe92d47f0;
constexpr u32 kMainMenuOnStringIdWord1 = 0xe590304c;

constexpr u32 kMainMenuSetDifficultyOffset = 0x0cb6b8;
constexpr u32 kMainMenuSetDifficultyWord0 = 0xe92d47f0;
constexpr u32 kMainMenuSetDifficultyWord1 = 0xe24ddf5e;

constexpr u32 kLayerDifficultySetDifficultyOffset = 0x0b01f4;
constexpr u32 kLayerDifficultySetDifficultyWord0 = 0xe92d47f0;
constexpr u32 kLayerDifficultySetDifficultyWord1 = 0xe24ddf56;

constexpr u32 kProfileButtonSetVisualsOffset = 0x0e63e8;
constexpr u32 kProfileButtonSetVisualsWord0 = 0xe92d41f0;
constexpr u32 kProfileButtonSetVisualsWord1 = 0xe5d03188;

constexpr u32 kLevelCompleteExecuteOffset = 0x2052c8;
constexpr u32 kLevelCompleteExecuteWord0 = 0xe92d4030;
constexpr u32 kLevelCompleteExecuteWord1 = 0xe5903010;

constexpr u32 kDifficultyAnimatorCtorOffset = 0x1e89cc;
constexpr u32 kDifficultyAnimatorCtorWord0 = 0xe92d45f0;
constexpr u32 kDifficultyAnimatorCtorWord1 = 0xe1a06001;

constexpr u32 kStringIdEventCtorOffset = 0x0c9c70;
constexpr u32 kStringIdEventCtorWord0 = 0xe59f3050;
constexpr u32 kStringIdEventCtorWord1 = 0xe92d4070;

constexpr u32 kDifficultyButtonVtableOffset = 0x47b288;

constexpr u32 kMainMenuWidgetHandlerOffset = 0xbc;
constexpr u32 kLayerDifficultyWidgetHandlerOffset = 0x4c;

struct SetDifficultyFrame {
    u32 widget_handler = 0;
    Difficulty difficulty = Difficulty::None;
    u32 saved_lr = 0;
};

struct ProfileVisualsFrame {
    u32 button = 0;
    u32 saved_lr = 0;
};

struct LevelCompleteFrame {
    u32 logic = 0;
    u32 saved_lr = 0;
};

struct AnimatorFrame {
    u32 animator = 0;
    u32 saved_lr = 0;
};

u32 g_fn_get_layout_widget = 0;
u32 g_fn_main_menu_on_string_id = 0;
u32 g_fn_main_menu_set_diff = 0;
u32 g_fn_layer_diff_set_diff = 0;
u32 g_fn_profile_set_visuals = 0;
u32 g_fn_level_complete_exec = 0;
u32 g_fn_diff_animator_ctor = 0;
u32 g_fn_fade_add_element = 0;
u32 g_fn_string_id_event_ctor = 0;

u32 g_fn_settings_inst = 0;
u32 g_fn_settings_cur_profile = 0;
u32 g_fn_savegame_get_diff = 0;
u32 g_fn_text_mgr_inst = 0;
u32 g_fn_text_mgr_get_string = 0;
u32 g_fn_stretch_btn_ctor = 0;
u32 g_fn_stretch_btn_set_text = 0;
u32 g_fn_sp_widget_ctor_stretch = 0;
u32 g_fn_sp_widget_dtor = 0;
u32 g_fn_wh_get_widget = 0;
u32 g_fn_layout_btn_set_selected = 0;
u32 g_fn_mutable_text_set_text = 0;
u32 g_fn_get_allocator = 0;
u32 g_fn_wstring_dealloc = 0;
u32 g_fn_entity_get_id = 0;

u32 g_set_diff_return_stub = 0;
u32 g_profile_visuals_return_stub = 0;
u32 g_level_complete_return_stub = 0;
u32 g_diff_animator_return_stub = 0;

// Lazily allocated guest scratch & cached strings (main thread).
u32 g_w_diff_night = 0;
u32 g_w_nightmare_fallback = 0;
u32 g_w_btn_nightmare = 0;
u32 g_w_btn_ok = 0;
u32 g_btn_ok_event = 0;
u32 g_text_sret_buf = 0;
u32 g_sp_scratch = 0;

thread_local std::vector<SetDifficultyFrame> g_set_diff_frames;
thread_local std::vector<ProfileVisualsFrame> g_profile_frames;
thread_local std::vector<LevelCompleteFrame> g_level_complete_frames;
thread_local std::vector<AnimatorFrame> g_animator_frames;

std::string read_guest_wstring(u32 str_addr) {
    if (!str_addr || !mem::range_mapped(str_addr, 8)) return {};
    const u32 begin = mem::r32(str_addr);
    const u32 end = mem::r32(str_addr + 4);
    if (!begin || end <= begin || ((end - begin) & 1u) != 0) return {};
    const u32 byte_len = end - begin;
    if (byte_len > 512 || !mem::range_mapped(begin, byte_len)) return {};
    std::string out;
    out.reserve(byte_len / 2);
    for (u32 off = 0; off < byte_len; off += 2) {
        const u16 ch = mem::r16(begin + off);
        if (ch == 0) break;
        out.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
    }
    return out;
}

void ensure_guest_scratch() {
    if (!g_w_diff_night) g_w_diff_night = guest::wstring(std::string(game::difficulty_string_id(Difficulty::Nightmare)));
    if (!g_w_nightmare_fallback)
        g_w_nightmare_fallback = guest::wstring(std::string(game::difficulty_label(Difficulty::Nightmare)));
    if (!g_w_btn_nightmare) g_w_btn_nightmare = guest::wstring(std::string(kNightmareButtonId));
    if (!g_w_btn_ok) g_w_btn_ok = guest::wstring(std::string(kOkButtonId));
    if (!g_text_sret_buf) g_text_sret_buf = mem::data_alloc(20, 4);
    if (!g_sp_scratch) g_sp_scratch = mem::data_alloc(8, 4);
}

u32 fetch_nightmare_label(bool& owns_allocation) {
    ensure_guest_scratch();
    owns_allocation = false;
    if (!g_text_sret_buf || !g_w_diff_night) return g_w_nightmare_fallback;
    for (u32 i = 0; i < 20; i += 4) mem::w32(g_text_sret_buf + i, 0);
    const u32 tm = cpu::call(g_fn_text_mgr_inst, {});
    if (!tm) return g_w_nightmare_fallback;
    cpu::call(g_fn_text_mgr_get_string, {g_text_sret_buf, tm, g_w_diff_night});
    if (read_guest_wstring(g_text_sret_buf).empty()) {
        cpu::call(g_fn_wstring_dealloc, {g_text_sret_buf});
        return g_w_nightmare_fallback;
    }
    owns_allocation = true;
    return g_text_sret_buf;
}

void release_nightmare_label(u32 text_wstr, bool owns_allocation) {
    if (owns_allocation && text_wstr) cpu::call(g_fn_wstring_dealloc, {text_wstr});
}

void sync_nightmare_button_selected(u32 widget_handler, bool selected) {
    if (!widget_handler) return;
    ensure_guest_scratch();
    if (!g_sp_scratch || !g_w_btn_nightmare) return;
    mem::w32(g_sp_scratch, 0);
    mem::w32(g_sp_scratch + 4, 0);
    cpu::call(g_fn_wh_get_widget, {g_sp_scratch, widget_handler, g_w_btn_nightmare});
    const u32 widget = mem::r32(g_sp_scratch);
    if (widget && mem::range_mapped(widget, 4) &&
        mem::r32(widget) == mem::ELF_BASE + kDifficultyButtonVtableOffset) {
        cpu::call(g_fn_layout_btn_set_selected, {widget, selected ? 1u : 0u});
    }
    cpu::call(g_fn_sp_widget_dtor, {g_sp_scratch});
}

// Hook 1: Build BTN_NIGHTMARE in UI_DIFFICULTY as a DifficultyButton labeled with localized "DIFF_NIGHT".
void on_get_layout_widget(cpu::Ctx& c) {
    const u32 sret = c.reg(0);
    const u32 layout_sp = c.reg(1);
    const u32 entity_sp = c.reg(2);
    if (!sret || !layout_sp || !entity_sp || !mem::range_mapped(layout_sp, 4) || !mem::range_mapped(entity_sp, 4))
        return;
    const u32 layout = mem::r32(layout_sp);
    const u32 entity = mem::r32(entity_sp);
    if (!layout || !entity) return;

    if (!is_nightmare_button(read_guest_wstring(layout + 0x10), read_guest_wstring(entity + 0x3c))) return;

    const u32 alloc = cpu::call(g_fn_get_allocator, {});
    if (!alloc) return;
    const u32 btn = guest::vcall(alloc, 0x0c, {0x104u, 0u, 0u, 4u, 0u});
    if (!btn) return;

    const u32 id_wstr = cpu::call(g_fn_entity_get_id, {entity});
    cpu::call(g_fn_stretch_btn_ctor, {btn, id_wstr, 0u, entity_sp});
    mem::w32(btn, mem::ELF_BASE + kDifficultyButtonVtableOffset);
    mem::w8(btn + 0x6cu, 1u);

    bool owns_label = false;
    const u32 label = fetch_nightmare_label(owns_label);
    if (label) cpu::call(g_fn_stretch_btn_set_text, {btn, label});
    release_nightmare_label(label, owns_label);

    cpu::call(g_fn_sp_widget_ctor_stretch, {sret, btn});
    cpu::skip_function(c, sret);
}

// Hook 2: Route BTN_NIGHTMARE clicks in LayerMainMenu Difficulty state (select, then confirm on 2nd tap).
void on_main_menu_string_id_event(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    const u32 ev = c.reg(1);
    if (!menu || !ev || !mem::range_mapped(menu + 0x4c, 4)) return;

    const u32 state = mem::r32(menu + 0x4c);
    if (state != kMainMenuDifficultyState) return;
    const std::string ev_id = read_guest_wstring(ev + 8);
    if (ev_id != kNightmareButtonId) return;

    const u32 settings = cpu::call(g_fn_settings_inst, {});
    const u32 prof_sp = settings ? cpu::call(g_fn_settings_cur_profile, {settings}) : 0;
    const u32 save_game = (prof_sp && mem::range_mapped(prof_sp, 4)) ? mem::r32(prof_sp) : 0;
    const Difficulty cur_diff =
        save_game ? game::difficulty_from_int(static_cast<int>(cpu::call(g_fn_savegame_get_diff, {save_game})))
                  : Difficulty::None;

    switch (decide_main_menu_click(state, ev_id, cur_diff)) {
        case ClickAction::SelectNightmare:
            cpu::call(g_fn_main_menu_set_diff, {menu, game::difficulty_index(Difficulty::Nightmare)});
            cpu::skip_function(c, 1);
            break;
        case ClickAction::ConfirmSelection:
            ensure_guest_scratch();
            if (!g_btn_ok_event && g_w_btn_ok) {
                const u32 buf = mem::data_alloc(0x20, 4);
                if (buf) {
                    cpu::call(g_fn_string_id_event_ctor, {buf, g_w_btn_ok});
                    g_btn_ok_event = buf;
                }
            }
            if (g_btn_ok_event) cpu::call(g_fn_main_menu_on_string_id, {menu, g_btn_ok_event});
            cpu::skip_function(c, 1);
            break;
        case ClickAction::Ignore:
            break;
    }
}

// Hooks 3 & 4: Keep BTN_NIGHTMARE's selected visual state synced in both difficulty layers.
void on_main_menu_set_difficulty_enter(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    const Difficulty diff = game::difficulty_from_int(static_cast<int>(c.reg(1)));
    g_set_diff_frames.push_back({menu ? menu + kMainMenuWidgetHandlerOffset : 0u, diff, c.lr()});
    c.set_reg(14, g_set_diff_return_stub);
}

void on_layer_difficulty_set_difficulty_enter(cpu::Ctx& c) {
    const u32 layer = c.reg(0);
    const Difficulty diff = game::difficulty_from_int(static_cast<int>(c.reg(1)));
    g_set_diff_frames.push_back({layer ? layer + kLayerDifficultyWidgetHandlerOffset : 0u, diff, c.lr()});
    c.set_reg(14, g_set_diff_return_stub);
}

void on_set_difficulty_return(cpu::Ctx& c) {
    if (g_set_diff_frames.empty()) {
        LOGE("nightmare-mode: setDifficulty return context missing");
        std::abort();
    }
    const SetDifficultyFrame frame = g_set_diff_frames.back();
    g_set_diff_frames.pop_back();
    const u32 ret = c.reg(0);

    sync_nightmare_button_selected(frame.widget_handler, is_nightmare(frame.difficulty));

    c.ret(ret);
    c.set_reg(14, frame.saved_lr);
}

// Hook 5: Populate the difficulty label on active Nightmare profile slots.
void on_profile_visuals_enter(cpu::Ctx& c) {
    g_profile_frames.push_back({c.reg(0), c.lr()});
    c.set_reg(14, g_profile_visuals_return_stub);
}

void on_profile_visuals_return(cpu::Ctx& c) {
    if (g_profile_frames.empty()) {
        LOGE("nightmare-mode: ProfileButton::setVisuals return context missing");
        std::abort();
    }
    const ProfileVisualsFrame frame = g_profile_frames.back();
    g_profile_frames.pop_back();
    const u32 ret = c.reg(0);

    if (frame.button && mem::range_mapped(frame.button + 0xec, 0xa8)) {
        const bool active = mem::r8(frame.button + 0x188) != 0;
        const Difficulty diff = game::difficulty_from_int(static_cast<int>(mem::r32(frame.button + 0x18c)));
        if (should_override_profile_label(active, diff)) {
            const u32 t0 = mem::r32(frame.button + 0xec);
            const u32 t1 = mem::r32(frame.button + 0x134);
            if (t0 || t1) {
                bool owns_label = false;
                const u32 label = fetch_nightmare_label(owns_label);
                if (label) {
                    if (t0) cpu::call(g_fn_mutable_text_set_text, {t0, label});
                    if (t1) cpu::call(g_fn_mutable_text_set_text, {t1, label});
                }
                release_nightmare_label(label, owns_label);
            }
        }
    }

    c.ret(ret);
    c.set_reg(14, frame.saved_lr);
}

// Hook 6: Allow completing the game on Nightmare to also satisfy COMPLETE_GAME_HARD.
void on_level_complete_execute_enter(cpu::Ctx& c) {
    const u32 logic = c.reg(0);
    if (!logic || !mem::range_mapped(logic, 0x14)) return;
    const Difficulty req_diff = game::difficulty_from_int(static_cast<int>(mem::r32(logic + 0x10)));
    if (req_diff != Difficulty::Hard) return;

    const u32 ach_data = mem::r32(logic + 0x04);
    const u32 level_idx = mem::r32(logic + 0x0c);
    if (!ach_data || level_idx >= 32 || !mem::range_mapped(ach_data, 4)) return;
    const u32 table = mem::r32(ach_data);
    if (!table || !mem::range_mapped(table + level_idx * 16, 8)) return;
    const u32 row_begin = mem::r32(table + level_idx * 16);
    const u32 row_end = mem::r32(table + level_idx * 16 + 4);
    if (!row_begin || row_end < row_begin + game::kDifficultyCount ||
        !mem::range_mapped(row_begin, game::kDifficultyCount))
        return;

    const bool hard_done = mem::r8(row_begin + game::difficulty_index(Difficulty::Hard)) != 0;
    const bool nightmare_done = mem::r8(row_begin + game::difficulty_index(Difficulty::Nightmare)) != 0;
    if (!should_satisfy_hard_achievement(req_diff, hard_done, nightmare_done)) return;

    mem::w32(logic + 0x10, game::difficulty_index(Difficulty::Nightmare));
    g_level_complete_frames.push_back({logic, c.lr()});
    c.set_reg(14, g_level_complete_return_stub);
}

void on_level_complete_execute_return(cpu::Ctx& c) {
    if (g_level_complete_frames.empty()) {
        LOGE("nightmare-mode: LevelCompleteLogic::execute return context missing");
        std::abort();
    }
    const LevelCompleteFrame frame = g_level_complete_frames.back();
    g_level_complete_frames.pop_back();
    const u32 ret = c.reg(0);

    if (frame.logic && mem::range_mapped(frame.logic + 0x10, 4))
        mem::w32(frame.logic + 0x10, game::difficulty_index(Difficulty::Hard));

    c.ret(ret);
    c.set_reg(14, frame.saved_lr);
}

// Hook 7: Register BTN_NIGHTMARE with DifficultyUIAnimator's FadeUIAnimator so it fades smoothly.
void on_diff_animator_ctor_enter(cpu::Ctx& c) {
    g_animator_frames.push_back({c.reg(0), c.lr()});
    c.set_reg(14, g_diff_animator_return_stub);
}

void on_diff_animator_ctor_return(cpu::Ctx& c) {
    if (g_animator_frames.empty()) {
        LOGE("nightmare-mode: DifficultyUIAnimator::ctor return context missing");
        std::abort();
    }
    const AnimatorFrame frame = g_animator_frames.back();
    g_animator_frames.pop_back();
    const u32 ret = c.reg(0);

    if (frame.animator && mem::range_mapped(frame.animator + 0x3c, 4)) {
        const u32 fade_anim = mem::r32(frame.animator + 0x3c);
        if (fade_anim) {
            ensure_guest_scratch();
            if (g_w_btn_nightmare) cpu::call(g_fn_fade_add_element, {fade_anim, g_w_btn_nightmare});
        }
    }

    c.ret(ret);
    c.set_reg(14, frame.saved_lr);
}

bool verify_words(u32 offset, u32 w0, u32 w1) {
    const u32 addr = mem::ELF_BASE + offset;
    return mem::range_mapped(addr, 8) && mem::r32(addr) == w0 && mem::r32(addr + 4) == w1;
}

}  // namespace

bool install() {
    g_set_diff_frames.clear();
    g_profile_frames.clear();
    g_level_complete_frames.clear();
    g_animator_frames.clear();

    g_fn_get_layout_widget = elf::find(
        "_ZN12LayoutWidget15getLayoutWidgetERKN5eastl10shared_ptrIN2im6layout6LayoutENS0_9allocatorENS0_17smart_ptr_"
        "deleterIS4_EEEERNS1_INS3_6EntityES5_NS6_ISB_EEEE");
    g_fn_main_menu_on_string_id = elf::find("_ZN13LayerMainMenu15onStringIdEventERK13StringIdEvent");
    g_fn_main_menu_set_diff = elf::find("_ZN13LayerMainMenu13setDifficultyEN8SaveGame10DifficultyE");
    g_fn_layer_diff_set_diff = elf::find("_ZN15LayerDifficulty13setDifficultyEN8SaveGame10DifficultyE");
    g_fn_profile_set_visuals = elf::find("_ZN13ProfileButton10setVisualsEN12LayoutWidget6VisualE");
    g_fn_level_complete_exec = elf::find("_ZN18LevelCompleteLogic7executeEv");
    g_fn_diff_animator_ctor = elf::find(
        "_ZN20DifficultyUIAnimatorC1EN5eastl10shared_ptrIN2im6layout6LayoutENS0_9allocatorENS0_17smart_ptr_deleterIS4_"
        "EEEEi");
    g_fn_fade_add_element =
        elf::find("_ZN14FadeUIAnimator10addElementERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    g_fn_string_id_event_ctor = mem::ELF_BASE + kStringIdEventCtorOffset;

    g_fn_settings_inst = elf::find("_ZN8Settings11getInstanceEv");
    g_fn_settings_cur_profile = elf::find("_ZNK8Settings17getCurrentProfileEv");
    g_fn_savegame_get_diff = elf::find("_ZNK8SaveGame13getDifficultyEv");
    g_fn_text_mgr_inst = elf::find("_ZN2im11TextManager11getInstanceEv");
    g_fn_text_mgr_get_string =
        elf::find("_ZN2im11TextManager9getStringEN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    g_fn_stretch_btn_ctor = elf::find(
        "_ZN13StretchButtonC2ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_"
        "6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    g_fn_stretch_btn_set_text =
        elf::find("_ZN13StretchButton7setTextERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    g_fn_sp_widget_ctor_stretch = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEEC1I13StretchButtonEEPT_");
    g_fn_sp_widget_dtor = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEED1Ev");
    g_fn_wh_get_widget =
        elf::find("_ZN13WidgetHandler15getLayoutWidgetERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    g_fn_layout_btn_set_selected = elf::find("_ZN12LayoutButton11setSelectedEa");
    g_fn_mutable_text_set_text =
        elf::find("_ZN2im6layout11MutableText7setTextERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    g_fn_get_allocator = elf::find("_Z19GetAllocatorForGamev");
    g_fn_wstring_dealloc =
        elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE14DeallocateSelfEv");
    g_fn_entity_get_id = elf::find("_ZN2im6layout6Entity5getIdEv");

    if (g_fn_get_layout_widget != mem::ELF_BASE + kGetLayoutWidgetOffset ||
        g_fn_main_menu_on_string_id != mem::ELF_BASE + kMainMenuOnStringIdOffset ||
        g_fn_main_menu_set_diff != mem::ELF_BASE + kMainMenuSetDifficultyOffset ||
        g_fn_layer_diff_set_diff != mem::ELF_BASE + kLayerDifficultySetDifficultyOffset ||
        g_fn_profile_set_visuals != mem::ELF_BASE + kProfileButtonSetVisualsOffset ||
        g_fn_level_complete_exec != mem::ELF_BASE + kLevelCompleteExecuteOffset ||
        g_fn_diff_animator_ctor != mem::ELF_BASE + kDifficultyAnimatorCtorOffset ||
        !g_fn_fade_add_element || !g_fn_settings_inst || !g_fn_settings_cur_profile || !g_fn_savegame_get_diff ||
        !g_fn_text_mgr_inst || !g_fn_text_mgr_get_string || !g_fn_stretch_btn_ctor ||
        !g_fn_stretch_btn_set_text || !g_fn_sp_widget_ctor_stretch || !g_fn_sp_widget_dtor ||
        !g_fn_wh_get_widget || !g_fn_layout_btn_set_selected || !g_fn_mutable_text_set_text ||
        !g_fn_get_allocator || !g_fn_wstring_dealloc || !g_fn_entity_get_id) {
        return false;
    }

    if (!verify_words(kMainMenuHideNightmareCheckOffset, kMainMenuHideNightmareWord0, kMainMenuHideNightmareWord1) ||
        !verify_words(kMainMenuHideNightmareCheckOffset + 8, kMainMenuHideNightmareWord2, kMainMenuHideNightmareWord3) ||
        !verify_words(kGetLayoutWidgetOffset, kGetLayoutWidgetWord0, kGetLayoutWidgetWord1) ||
        !verify_words(kMainMenuOnStringIdOffset, kMainMenuOnStringIdWord0, kMainMenuOnStringIdWord1) ||
        !verify_words(kMainMenuSetDifficultyOffset, kMainMenuSetDifficultyWord0, kMainMenuSetDifficultyWord1) ||
        !verify_words(kLayerDifficultySetDifficultyOffset, kLayerDifficultySetDifficultyWord0,
                      kLayerDifficultySetDifficultyWord1) ||
        !verify_words(kProfileButtonSetVisualsOffset, kProfileButtonSetVisualsWord0, kProfileButtonSetVisualsWord1) ||
        !verify_words(kLevelCompleteExecuteOffset, kLevelCompleteExecuteWord0, kLevelCompleteExecuteWord1) ||
        !verify_words(kDifficultyAnimatorCtorOffset, kDifficultyAnimatorCtorWord0, kDifficultyAnimatorCtorWord1) ||
        !verify_words(kStringIdEventCtorOffset, kStringIdEventCtorWord0, kStringIdEventCtorWord1) ||
        !mem::range_mapped(mem::ELF_BASE + kMainMenuHideNightmareFlagOffset, 1) ||
        !mem::range_mapped(mem::ELF_BASE + kDifficultyButtonVtableOffset, 4)) {
        return false;
    }

    if (!g_set_diff_return_stub)
        g_set_diff_return_stub = cpu::register_hle("setDifficulty return (nightmare)", on_set_difficulty_return);
    if (!g_profile_visuals_return_stub)
        g_profile_visuals_return_stub =
            cpu::register_hle("ProfileButton::setVisuals return (nightmare)", on_profile_visuals_return);
    if (!g_level_complete_return_stub)
        g_level_complete_return_stub =
            cpu::register_hle("LevelCompleteLogic::execute return (nightmare)", on_level_complete_execute_return);
    if (!g_diff_animator_return_stub)
        g_diff_animator_return_stub =
            cpu::register_hle("DifficultyUIAnimator::ctor return (nightmare)", on_diff_animator_ctor_return);
    if (!g_set_diff_return_stub || !g_profile_visuals_return_stub || !g_level_complete_return_stub ||
        !g_diff_animator_return_stub)
        return false;

    if (!cpu::hook_entry(g_fn_get_layout_widget, "LayoutWidget::getLayoutWidget (nightmare)", on_get_layout_widget) ||
        !cpu::hook_entry(g_fn_main_menu_on_string_id, "LayerMainMenu::onStringIdEvent (nightmare)",
                         on_main_menu_string_id_event) ||
        !cpu::hook_entry(g_fn_main_menu_set_diff, "LayerMainMenu::setDifficulty (nightmare)",
                         on_main_menu_set_difficulty_enter) ||
        !cpu::hook_entry(g_fn_layer_diff_set_diff, "LayerDifficulty::setDifficulty (nightmare)",
                         on_layer_difficulty_set_difficulty_enter) ||
        !cpu::hook_entry(g_fn_profile_set_visuals, "ProfileButton::setVisuals (nightmare)", on_profile_visuals_enter) ||
        !cpu::hook_entry(g_fn_level_complete_exec, "LevelCompleteLogic::execute (nightmare)",
                         on_level_complete_execute_enter) ||
        !cpu::hook_entry(g_fn_diff_animator_ctor, "DifficultyUIAnimator::ctor (nightmare)",
                         on_diff_animator_ctor_enter)) {
        return false;
    }

    // Prevent LayerMainMenu::setLayout from running its one-time BTN_NIGHTMARE hide & 3-button shift block.
    mem::w8(mem::ELF_BASE + kMainMenuHideNightmareFlagOffset, 1);

    LOGI("nightmare-mode: enabled Nightmare difficulty (DIFF_NIGHT) in UI_DIFFICULTY");
    return true;
}

}  // namespace nightmare_mode
