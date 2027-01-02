#include "game_patches.h"
#include "host_file.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <utility>

#include <SDL.h>

#include "config.h"
#include "control_prompts.h"
#include "cpu.h"
#include "elf_loader.h"
#include "bullet_world_guard.h"
#include "floor_drop_fixes.h"
#include "frustum_culling.h"
#include "guest_util.h"
#include "attack_range.h"
#include "floor_step.h"
#include "headless_damage.h"
#include "pickup_label.h"
#include "high_fps_physics.h"
#include "kinesis_hold.h"
#include "hle/gles.h"
#include "hle/hle.h"
#include "input.h"
#include "custom_map.h"
#include "ipad_assets.h"
#include "level_index.h"
#include "log.h"
#include "log_path.h"
#include "texpack.h"
#include "ui_atlas.h"
#include "menu_geometry.h"
#include "render/native.h"
#include "rig_credits.h"
#include "rig_story.h"
#include "achievement_popup.h"
#include "fire_mode_switch.h"
#include "ripper_blade.h"
#include "room_fog.h"
#include "sbin.h"
#include "settings.h"
#include "solver_init.h"
#include "subtitle_defaults.h"
#include "audio_voices.h"
#include "native_audio.h"
#include "ng_plus_difficulty.h"
#include "nightmare_mode.h"
#include "sound_base_patch.h"
#include "survival_mode.h"
#include "survival_mode_core.h"
#include "unlock_hard.h"
#include "weapon_cooldowns.h"
#include "zero_g_jump.h"

namespace patches {

namespace {

// ---------------------------------------------------------------- menu data
constexpr const char* kLanguages[] = {"en-us", "de-de", "fr-fr", "it-it", "es-es", "ru-ru", "ja-jp", "ko-kr", "zh-cn"};

std::vector<u8> read_file(const std::string& p) {
    std::vector<u8> v;
    if (std::FILE* f = host_file::open(p, "rb")) {
        std::fseek(f, 0, SEEK_END);
        v.resize(size_t(std::ftell(f)));
        std::fseek(f, 0, SEEK_SET);
        if (std::fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
        std::fclose(f);
    }
    return v;
}

template <class T> T get(const u8* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
template <class T> void put(u8* p, T v) { std::memcpy(p, &v, sizeof v); }

// The port's changes to layouts.xml.sb.
bool g_main_menu_quit_added = false;
bool g_rig_credits_ready = false, g_rig_story_ready = false;

bool patch_layouts(sbin::Database& db) {
    int s_layout = db.find_struct("Layout"), s_entity = db.find_struct("Entity"), s_vertex = db.find_struct("Vertex");
    if (s_layout < 0 || s_entity < 0 || s_vertex < 0) return false;
    const int o_id = db.field_offset(s_layout, "layoutId"), o_ents = db.field_offset(s_layout, "entities");
    const int o_name = db.field_offset(s_entity, "entityName"), o_str = db.field_offset(s_entity, "stringId");
    const int o_lay = db.field_offset(s_entity, "layout"), o_verts = db.field_offset(s_entity, "vertices");
    const int o_x = db.field_offset(s_vertex, "x"), o_y = db.field_offset(s_vertex, "y");
    const int esize = db.struct_size(s_entity), lsize = db.struct_size(s_layout);

    auto find_layout = [&](const char* name) -> long {
        u16 id = db.find_string(name);
        for (size_t i = 0; id && i < db.object_count(); i++)
            if (db.kind(i) == 0 && db.struct_of(i) == s_layout && get<u16>(db.body(i) + o_id) == id) return long(i);
        return -1;
    };
    auto entities = [&](size_t layout) { return size_t(get<s32>(db.body(layout) + o_ents)); };
    auto clone_array = [&](size_t arr, float dx, float dy) -> s32 {
        u32 n = db.array_count(arr), stride = db.array_stride(arr);
        std::vector<u8> d(db.body(arr), db.body(arr) + size_t(n) * stride);
        for (u32 i = 0; i < n; i++) {
            u8* v = &d[i * stride];
            put<float>(v + o_x, get<float>(v + o_x) + dx);
            put<float>(v + o_y, get<float>(v + o_y) + dy);
        }
        return s32(db.add_array(db.array_elem_type(arr), db.array_struct(arr), n, d));
    };
    auto first_vertex = [&](const u8* e, int off) {
        s32 v = get<s32>(e + o_verts);
        return v < 0 ? 0.0f : get<float>(db.body(size_t(v)) + off);
    };

    std::vector<s32> new_layouts;

    // Quit belongs in the bottom bar, using the same artwork and font as its neighbours.
    // The game creates widgets only for known menu entities, so Quit remains a port
    // hit target which sends the same back key as Escape (including confirmation).
    {
        long button = find_layout("UI_BUTTON_MAIN"), off = find_layout("UI_BUTTON_MAIN_OFF"),
             on = find_layout("UI_BUTTON_MAIN_ON"), menu = find_layout("UI_MAIN");
        const int o_type = db.field_offset(s_entity, "type"), o_image = db.field_offset(s_entity, "image"),
                  o_width = db.field_offset(s_entity, "width"), o_height = db.field_offset(s_entity, "height"),
                  o_anchor_x = db.field_offset(s_vertex, "anchorx"), o_anchor_y = db.field_offset(s_vertex, "anchory");
        if (button >= 0 && off >= 0 && on >= 0 && menu >= 0 && o_type >= 0 && o_image >= 0 &&
            o_width >= 0 && o_height >= 0 && o_anchor_x >= 0 && o_anchor_y >= 0) {
            float k = menu_nav::ui_scale(g_config.screen_h);
            auto bar = menu_nav::main_menu_bar(g_config.screen_w / k);
            auto x_vertices = [&](s32 arr, float scale, float x = 0.0f, bool absolute = false,
                                  float dy = 0.0f, bool local_y = false) {
                u32 n = db.array_count(size_t(arr)), stride = db.array_stride(size_t(arr));
                std::vector<u8> data(db.body(size_t(arr)), db.body(size_t(arr)) + size_t(n) * stride);
                for (u32 i = 0; i < n; i++) {
                    u8* v = &data[i * stride];
                    put<float>(v + o_x, get<float>(v + o_x) * scale + x);
                    put<float>(v + o_y, get<float>(v + o_y) + dy);
                    if (absolute) put<float>(v + o_anchor_x, 0);
                    if (local_y) put<float>(v + o_anchor_y, 0);
                }
                return s32(db.add_array(db.array_elem_type(size_t(arr)), db.array_struct(size_t(arr)), n, data));
            };
            auto copy_button = [&](long source, const char* id, bool quit, bool extras = false) {
                size_t arr = entities(size_t(source));
                u32 n = db.array_count(arr), kept = 0;
                std::vector<u8> src(db.body(arr), db.body(arr) + size_t(n) * esize), out;
                for (u32 i = 0; i < n; i++) {
                    u8* e = &src[i * esize];
                    std::string name = db.string(get<u16>(e + o_name));
                    if (quit && name != "BTN" && name != "BTN_TEXT" && name != "STORY") continue;
                    s32 verts = get<s32>(e + o_verts);
                    if (verts >= 0) put<s32>(e + o_verts, x_vertices(verts, bar.scale));
                    put<float>(e + o_width, get<float>(e + o_width) * bar.scale);
                    std::string child = db.string(get<u16>(e + o_lay));
                    if (const char* replacement = menu_nav::main_menu_child_layout(child, extras))
                        put<u16>(e + o_lay, db.add_string(replacement));
                    if (quit && name == "BTN_TEXT" && verts >= 0) {
                        put<u16>(e + o_name, db.add_string("TEXT_QUIT"));
                        put<u16>(e + o_type, db.add_string("TEXT"));
                        put<u16>(e + o_str, db.add_string("PORT_QUIT_GAME"));
                        // Keep the neighbours' left-aligned caption, font and baseline.
                    }
                    if (quit && name == "BTN") put<u16>(e + o_name, db.add_string("QUIT_BACKGROUND"));
                    if (quit && name == "STORY" && verts >= 0) {
                        auto icon = bar.quit_icon_rect();
                        put<u16>(e + o_name, db.add_string("ICON_QUIT"));
                        put<u16>(e + o_image, db.add_string("icons/icon_close_off.tif"));
                        put<float>(e + o_width, icon.w);
                        put<float>(e + o_height, icon.h);
                        put<s32>(e + o_verts, x_vertices(verts, 0, icon.x, true, icon.y - first_vertex(e, o_y), true));
                    }
                    out.insert(out.end(), e, e + esize);
                    kept++;
                }
                s32 copied = s32(db.add_array(16, u16(s_entity), kept, out));
                std::vector<u8> lay(db.body(size_t(source)), db.body(size_t(source)) + lsize);
                put<u16>(lay.data() + o_id, db.add_string(id));
                put<s32>(lay.data() + o_ents, copied);
                s32 layout = s32(db.add_struct_object(u16(s_layout), lay));
                new_layouts.push_back(layout);
                return layout;
            };
            copy_button(off, "UI_BUTTON_MAIN_PORT_OFF", false);
            copy_button(on, "UI_BUTTON_MAIN_PORT_ON", false);
            copy_button(button, "UI_BUTTON_MAIN_PORT", false);
            // Extras has its own wrapper to carry Quit through the native fade.
            // Give that wrapper independent mutable captions/icons too: sharing
            // the other wrapper's children lets Extras overwrite Info's visuals.
            copy_button(off, "UI_BUTTON_MAIN_PORT_EXTRAS_OFF", false);
            copy_button(on, "UI_BUTTON_MAIN_PORT_EXTRAS_ON", false);
            s32 extras = copy_button(button, "UI_BUTTON_MAIN_PORT_EXTRAS", false, true);
            copy_button(off, "UI_BUTTON_QUIT_BOTTOM", true);
            size_t arr = entities(size_t(menu));
            u32 m = db.array_count(arr);
            std::vector<u8> d(db.body(arr), db.body(arr) + size_t(m) * esize);
            std::vector<u8> quit;
            const char* names[] = {"BTN_PLAY", "BTN_OPTIONS", "BTN_INFO", "BTN_EXTRAS", "BTN_QUITGAME"};
            for (u32 i = 0; i < m; i++) {
                u8* e = &d[i * esize];
                std::string name = db.string(get<u16>(e + o_name));
                for (int slot : {0, 1, 2, 3}) {
                    if (name != names[slot]) continue;
                    s32 verts = get<s32>(e + o_verts);
                    float old_x = first_vertex(e, o_x);
                    put<s32>(e + o_verts, x_vertices(verts, bar.scale, bar.x[size_t(slot)] - old_x * bar.scale, true));
                    put<u16>(e + o_lay, db.add_string(slot == 3 ? "UI_BUTTON_MAIN_PORT_EXTRAS" : "UI_BUTTON_MAIN_PORT"));
                    if (slot == 0) quit.assign(e, e + esize);
                }
            }
            if (!quit.empty()) {
                put<u16>(quit.data() + o_name, db.add_string("PORT_QUIT"));
                put<u16>(quit.data() + o_lay, db.add_string("UI_BUTTON_QUIT_BOTTOM"));
                s32 verts = get<s32>(quit.data() + o_verts);
                // Inherit Extras' existing fade phase and visibility. A separate
                // FadeUIAnimator entry would change its staggered sequence.
                auto local = bar.quit_local_rect();
                float dx = local.x - first_vertex(quit.data(), o_x), dy = local.y - first_vertex(quit.data(), o_y);
                put<s32>(quit.data() + o_verts, x_vertices(verts, 1, dx, true, dy, true));
                size_t extra_arr = entities(size_t(extras));
                u32 extra_count = db.array_count(extra_arr);
                std::vector<u8> children(db.body(extra_arr), db.body(extra_arr) + size_t(extra_count) * esize);
                children.insert(children.end(), quit.begin(), quit.end());
                db.add_array(16, u16(s_entity), extra_count + 1, children);
                db.replace_with_last(extra_arr);
                db.add_array(16, u16(s_entity), m, d);
                db.replace_with_last(arr);
                g_main_menu_quit_added = true;
                LOGI("menu patch: bottom bar Play / Options / Info / Extras / Quit (horizontal scale %.3f)", bar.scale);
            }
        }
    }

    // Register them in the list of all layouts
    const long known = find_layout("UI_MAIN");
    for (size_t i = 0; known >= 0 && !new_layouts.empty() && i < db.object_count(); i++) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != 15) continue;
        u32 n = db.array_count(i);
        std::vector<u8> d(db.body(i), db.body(i) + size_t(n) * 4);
        bool has = false;
        for (u32 k = 0; k < n; k++) has |= get<s32>(&d[k * 4]) == s32(known);
        if (!has) continue;
        for (s32 l : new_layouts) {
            d.resize(d.size() + 4);
            put<s32>(&d[d.size() - 4], l);
        }
        db.add_array(15, db.array_struct(i), u32(d.size() / 4), d);
        db.replace_with_last(i);
        break;
    }

    // The tutorials' touch graphics (arrows, the hand, device pictures) are taken out: in every tutorial
    // layout everything except the text box is hidden and moved far off screen. The text stays.
    {
        const int o_vis = db.field_offset(s_entity, "isVisible");
        int hidden = 0;
        for (const char* name : {"HUD_TUTORIAL_MOVE", "HUD_TUTORIAL_LOOK", "HUD_TUTORIAL_ROTATE", "HUD_TUTORIAL_SHAKE", "HUD_TUTORIAL_STASIS",
                                 "HUD_TUTORIAL_KINESIS", "HUD_TUTORIAL_SWIPES", "HUD_TUTORIAL_SHOOT", "HUD_TUTORIAL_QUICKTURN", "HUD_TUTORIAL_RIG",
                                 "HUD_TUTORIAL_MOVE_BUTTON", "HUD_TUTORIAL_MOVE_ARROWS", "HUD_TUTORIAL_LOOK_BUTTON", "HUD_TUTORIAL_SHOOT_BUTTON",
                                 "HUD_TUTORIAL_KINESIS_BUTTON", "HUD_TUTORIAL_QUICKTURN_BUTTON", "HUD_TUTORIAL_RIG_BUTTON", "HUD_TUTORIAL_ROTATE_MAIN",
                                 "HUD_TUTORIAL_SHAKE_MAIN", "HUD_TUTORIAL_ROTATE_ARROWS", "HUD_TUTORIAL_ROTATE_ICON", "HUD_TUTORIAL_SHAKE_ARROWS",
                                 "HUD_TUTORIAL_SHAKE_ICON", "HUD_TUTORIAL_IPHONE_BASE"}) {
            long l = find_layout(name);
            if (l < 0) continue;
            size_t arr = entities(size_t(l));
            u32 n = db.array_count(arr);
            std::vector<u8> d(db.body(arr), db.body(arr) + size_t(n) * esize);
            for (u32 i = 0; i < n; i++) {
                u8* e = &d[i * esize];
                if (db.string(get<u16>(e + o_name)) == "TUTORIAL_TEXT") continue;
                if (o_vis >= 0) put<u8>(e + o_vis, 0);
                s32 v = get<s32>(e + o_verts);
                if (v >= 0) put<s32>(e + o_verts, clone_array(size_t(v), 0, 100000.0f));
                hidden++;
            }
            db.add_array(16, u16(s_entity), n, d);
            db.replace_with_last(arr);
        }
        LOGI("menu patch: %d tutorial touch graphics hidden", hidden);
    }

    if (g_rig_credits_ready && rig_credits::patch_layout(db)) {
        rig_credits::layout_added();
        LOGI("menu patch: read-only RIG credits counter added beside power nodes");
    }
    if (g_rig_story_ready && rig_story::patch_layout(db, float(g_config.screen_w) / menu_nav::ui_scale(g_config.screen_h))) {
        rig_story::layout_added();
        LOGI("menu patch: chapter and objective added to the RIG and the start menu");
    }
    if (!survival::available() && survival_core::patch_android_play_layout(db)) {
        LOGI("menu patch: Android-only UI_PLAY configured for Story and Chapter Select");
    }
    if (survival_core::patch_retail_select_layouts(
            db, float(g_config.screen_w) / menu_nav::ui_scale(g_config.screen_h))) {
        LOGI("menu patch: retail 2-card Survival and Chapter Select layouts configured");
    }
    if (!survival::ipad_menu_art_available() && survival_core::patch_android_select_art(db)) {
        LOGI("menu patch: page arrows and Chapter Select cards use Android artwork");
    }
    survival_core::fit_menu_arrows(db, float(g_config.screen_w) / menu_nav::ui_scale(g_config.screen_h));
    return true;
}

std::atomic<bool> g_pad_text_active{false};
std::atomic<input::SwipePromptContext> g_swipe_ctx{input::SwipePromptContext::struggle};
u32 fn_wstring_assign = 0;

// Adds the new text ids to a language's string table.
bool patch_strings(sbin::Database& db, const std::string& language) {
    int s_table = db.find_struct("StringTable"), s_pair = db.find_struct("StringPair");
    if (s_table < 0 || s_pair < 0) return false;
    const int o_pairs = db.field_offset(s_table, "stringpairs");
    const int o_id = db.field_offset(s_pair, "stringid"), o_text = db.field_offset(s_pair, "string");
    for (size_t i = 0; i < db.object_count(); i++) {
        if (db.kind(i) != 0 || db.struct_of(i) != s_table) continue;
        size_t arr = size_t(get<s32>(db.body(i) + o_pairs));
        u32 n = db.array_count(arr), stride = db.array_stride(arr);
        std::vector<u8> d(db.body(arr), db.body(arr) + size_t(n) * stride);
        std::vector<u8> proto(d.begin(), d.begin() + stride);  // keeps halversion etc.
        auto add = [&](const std::string& id, const std::string& text) {
            std::vector<u8> e = proto;
            put<u16>(&e[size_t(o_id)], db.add_string(id));
            put<u16>(&e[size_t(o_text)], db.add_string(text));
            d.insert(d.end(), e.begin(), e.end());
        };
        // English: rewrite the base touch instructions as a fallback; live lookups are
        // formatted dynamically in on_get_string() to reflect custom bindings, active device,
        // controller family, combine_kinesis, and stomp-vs-slash-vs-grapple swipe context.
        if (language == "en-us") {
            const input::PromptBindings base_bindings{
                input::combine_kinesis(),
                false,
                input::display_code_name(input::kPadCode + SDL_CONTROLLER_BUTTON_A, input::PadFamily::xbox),
                [](const char* action) {
                    return input::action_label_for(action, false, input::PadFamily::xbox);
                },
            };
            // Not a bug to fix here: the "Brutal" achievement (PLASMA_SAW_BRUTE) needs the Plasma SAW, but its
            // PLASMA_SAW_BRUTE_DESC text wrongly says "Plasma Cutter". The game never shows that text:
            // Achievement::getDesc (0x2035cc) uses BRUTE_PLAMSA instead (retail typo for "plasma", not a cutter
            // id), which correctly says "Plasma Saw". The iOS / iPad string tables have the same pair.
            // The rule itself: any hit on the Brute from a gun other than Stasis, or from any explosion (even an
            // Exploder's), rules that Brute out (GameObjectBrute::preDamageReceived, flag +0x214).
            int base_changed = 0;
            for (u32 k = 0; k < n; k++) {
                u8* e = &d[size_t(k) * stride];
                const std::string id = db.string(get<u16>(e + o_id));
                std::string formatted;
                if (id == "CHAP_DESC") {
                    put<u16>(e + o_text, db.add_string("Play any unlocked chapter. No progress is saved."));
                } else if (id == "CHAP_SEL" && !survival::available()) {
                    // Android-only Story / Chapter buttons; with the iPad assets the four tiles keep "Chapter".
                    put<u16>(e + o_text, db.add_string("Replay Chapter"));
                } else if (id == "UNLOCK_HARD_TEXT") {
                    put<u16>(e + o_text,
                             db.add_string("You have unlocked Hard and Nightmare difficulties. True terror starts here."));
                } else if (input::format_prompt(id, base_bindings, input::SwipePromptContext::struggle, formatted)) {
                    put<u16>(e + o_text, db.add_string(formatted));
                    base_changed++;
                }
            }
            LOGI("strings: %d touch instructions reworded (live dynamic prompt formatting active)", base_changed);
        }
        add("PORT_QUIT_GAME", "Quit");
        db.add_array(16, u16(s_pair), u32(d.size() / stride), d);
        db.replace_with_last(arr);
        return true;
    }
    return false;
}

// The arrow that says a melee or stomp would land here. Objects that need one (stomp boxes, power switches, the last
// boss) ask for it every frame, and so does every enemy in reach, through walls too. The Melee/Stomp Arrow option
// turns off the enemies' one. Only the drawing: the game also goes by it to accept those swipes on a touchscreen.
struct ObjectHintSite {
    const char* sym;
    u32 ret;  // where its GameWorld::addEnvFlag call returns to
};
constexpr ObjectHintSite kObjectHintSites[] = {
    {"_ZN18GameObjectStompBox8onUpdateEi", 0xf4},
    {"_ZN21GameObjectShootSwitch26updateSlashEnvironmentFlagEv", 0x1a4},
    {"_ZN28GameObjectShootSwitchCovered26updateSlashEnvironmentFlagEv", 0x14c},
    {"_ZN14GameObjectBoss22updateEnvironmentFlagsEv", 0x28c},
    {"_ZN14GameObjectBoss22updateEnvironmentFlagsEv", 0x2d8},
    {"_ZN20DementiaDoppleganger8onUpdateEi", 0x18c},
};
constexpr u32 kObjectHintMs = 250;  // still wanted this long after it was last asked for
u32 g_object_hint_sites[std::size(kObjectHintSites)] = {};
std::atomic<u32> g_object_hint_ms{0};
void on_add_env_flag(cpu::Ctx& c) {
    if (std::find(std::begin(g_object_hint_sites), std::end(g_object_hint_sites), c.lr()) != std::end(g_object_hint_sites))
        g_object_hint_ms = SDL_GetTicks() | 1;
}

void on_render_stomp_slash_swipe(cpu::Ctx& c) {
    if (!settings::get_int("melee_arrow", 0) && (!g_object_hint_ms || SDL_GetTicks() - g_object_hint_ms > kObjectHintMs)) {
        cpu::skip_function(c, 0);
        return;
    }
    const u32 hud = c.reg(0);
    if (hud >= 0x10000 && mem::range_mapped(hud + input::kHudStompSlashModeOffset, 1)) {
        g_swipe_ctx.store(input::swipe_context_for_hud_mode(mem::r8(hud + input::kHudStompSlashModeOffset)),
                          std::memory_order_relaxed);
    }
}

void on_render_hud_swipe(cpu::Ctx&) {
    g_swipe_ctx.store(input::SwipePromptContext::struggle, std::memory_order_relaxed);
}

// Dynamic English prompt resolution reflecting live custom bindings, active device/family,
// combine_kinesis, and stomp-vs-slash-vs-grapple swipe context.
void on_get_string(cpu::Ctx& c) {
    if (!g_pad_text_active.load(std::memory_order_relaxed) || !fn_wstring_assign) return;
    const u32 ws = c.reg(1), out = c.reg(2);
    if (ws < 0x10000 || out < 0x10000 || !mem::range_mapped(ws, 8) || !mem::range_mapped(out, 12)) return;
    const u32 b = mem::r32(ws), e = mem::r32(ws + 4);
    if (b < 0x10000 || e <= b || e - b > 96 || !mem::range_mapped(b, e - b)) return;
    std::string id;
    id.reserve((e - b) / 2);
    for (u32 p = b; p < e; p += 2) {
        const u16 ch = mem::r16(p);
        if (ch == 0 || ch > 0x7f) return;
        id += char(ch);
    }
    if (!input::is_prompt_id(id)) return;
    const auto swipe_ctx = (id == "SWIPE")
                               ? g_swipe_ctx.exchange(input::SwipePromptContext::struggle, std::memory_order_relaxed)
                               : input::SwipePromptContext::struggle;
    const bool pad = input::using_pad();
    const input::PadFamily family = input::pad_family();
    const input::PromptBindings live{
        input::combine_kinesis(),
        pad,
        input::display_code_name(input::kPadCode + SDL_CONTROLLER_BUTTON_A, family),
        [pad](const char* action) { return input::action_label(action, pad); },
    };
    std::string formatted;
    if (!input::format_prompt(id, live, swipe_ctx, formatted)) return;
    constexpr size_t kMaxPromptUnits = 4095;  // (the Help page is the long one)
    static u32 scratch = 0;
    if (!scratch) scratch = mem::data_alloc(u32((kMaxPromptUnits + 1) * 2), 2);
    std::vector<uint16_t> units;
    input::utf8_to_utf16(formatted, units, kMaxPromptUnits);
    for (size_t i = 0; i < units.size(); i++) mem::w16(scratch + u32(i * 2), units[i]);
    mem::w16(scratch + u32(units.size() * 2), 0);
    cpu::call(fn_wstring_assign, {out, scratch, scratch + u32(units.size() * 2)});
    cpu::skip_function(c, 1);
}

// The tutorial box keeps the text it was given when it opened. Its last title / text ids are remembered,
// and when the device, controller family, or bindings/options change, the box is given them again at once.
u32 g_tut = 0, g_tut_vt = 0, fn_set_tut = 0;
std::string g_tut_title, g_tut_text;
std::string read_wstring(u32 ws) {
    std::string out;
    if (ws < 0x10000) return out;
    u32 b = mem::r32(ws), e = mem::r32(ws + 4);
    if (b < 0x10000 || e <= b || e - b > 200) return out;
    for (u32 p = b; p < e; p += 2) out += char(mem::r16(p));
    return out;
}

void on_set_tutorial_text(cpu::Ctx& c) {
    g_tut = c.reg(0);
    g_tut_vt = mem::r32(g_tut);
    g_tut_title = read_wstring(c.reg(1));
    g_tut_text = read_wstring(c.reg(2));
}
void refresh_tutorial_text() {
    static int last_state = -1;
    static unsigned last_gen = 0;
    const int state = (input::using_pad() ? 1 : 0) | (int(input::pad_family()) << 1);
    const unsigned gen = input::binding_generation();
    if (state == last_state && gen == last_gen) return;
    const bool first = last_state < 0;
    last_state = state;
    last_gen = gen;
    if (first || !g_tut || !fn_set_tut || g_tut_text.empty()) return;
    input::run_on_game_thread([t = g_tut, vt = g_tut_vt, title = g_tut_title, text = g_tut_text](unsigned) {
        if (mem::r32(t) != vt) return;  // the tutorial object is gone
        cpu::call(fn_set_tut, {t, guest::wstring(title), guest::wstring(text)});
    });
}

std::mutex g_asset_lock;
std::map<std::string, std::shared_ptr<const std::vector<u8>>> g_assets;

std::atomic<u32> g_loading_wait_ticks{0};  // LayerLoadingWait seen updating
u32 fn_play_sound = 0;

// Patches one instruction after checking it is the expected one.
bool patch_insn(u32 off, u32 expect, u32 insn) {
    u32 a = mem::ELF_BASE + off;
    if (mem::r32(a) != expect) {
        LOGW("unexpected instruction at %08x (%08x)", a, mem::r32(a));
        return false;
    }
    mem::w32(a, insn);
    return true;
}

// debug: --level MAP_ID (e.g. 01_gov_02) replaces the first level loaded (the menu backdrop is
// also the world a new game continues in)
std::string g_level_override;
bool g_titan_station_level = false;  // 06_titan_01 is loaded
std::string g_current_level;
void on_load_level(cpu::Ctx& c) {
    std::string id;
    for (u32 p = mem::r32(c.reg(1)), e = mem::r32(c.reg(1) + 4); p && p < e && id.size() < 64; p += 2) id += char(mem::r16(p));
    LOGI("loading level %s", id.c_str());
    render::scene_changed();
    std::string effective_id = id;
    if (!g_level_override.empty() && id != g_level_override) {
        LOGI("debug: loading %s instead", g_level_override.c_str());
        effective_id = g_level_override;
        c.set_reg(1, guest::wstring(g_level_override));
        g_level_override.clear();
    }
    g_current_level = effective_id;
    g_titan_station_level = effective_id == frustum_culling::titan_station::kLevelId;
    survival::on_level_load(effective_id);
}

// ---------------------------------------------------------------- portal culling
// PortalCulling::updateViewCulling finds the sector containing the camera point; if the point is
// outside every sector's box (seen after elevator rides) it finds none and every room is hidden,
// leaving only moving objects such as the elevator car drawn over black. Hooked right after the
// lookup (r0 = sector found, r6 = PortalCulling, point at sp+0xb0): fall back to the nearest sector.
float fval(u32 a) {
    float f;
    u32 v = mem::r32(a);
    std::memcpy(&f, &v, 4);
    return f;
}
void wfval(u32 a, float f) {
    u32 v;
    std::memcpy(&v, &f, 4);
    mem::w32(a, v);
}
u32 fn_update_view_culling_internal = 0;

// Widens the screen-space frustum corner rect passed to Frustum::Frustum so objects,
// portals, and off-screen moving shadow casters near widescreen edges do not pop out.
void on_frustum_ctor(cpu::Ctx& c) {
    const u32 cam = c.reg(1), tl = c.reg(2), br = c.reg(3);
    if (cam < 0x10000 || tl < 0x10000 || br < 0x10000) return;
    if (!mem::range_mapped(cam + 0x148, 8) || !mem::range_mapped(tl, 8) || !mem::range_mapped(br, 8)) return;
    const float aspect = fval(cam + 0x148), fov_y = fval(cam + 0x14c);
    const auto rect = frustum_culling::expand_cull_rect(fval(tl), fval(tl + 4), fval(br), fval(br + 4), aspect, fov_y);
    wfval(tl, rect.x0);
    wfval(tl + 4, rect.y0);
    wfval(br, rect.x1);
    wfval(br + 4, rect.y1);
}

bool g_hide_titan_corridor = false;  // this frame's decision (see frustum_culling::titan_station)
float g_cull_point[3] = {};          // the point whose room the traversal starts from: the player

bool read_vec(u32 a, float out[3]) {
    if (a < 0x10000 || !mem::range_mapped(a, 12)) return false;
    for (u32 k = 0; k < 3; k++) out[k] = fval(a + 4 * k);
    return true;
}

// The exit door's portal is enabled from the frame the door starts to open until it has closed completely
// (GameObjectDoor::stateTransition -> GameWorld::onPortalChanged).
bool titan_exit_door_closed(u32 pc) {
    if (!mem::range_mapped(pc + 4, 8)) return false;
    for (u32 q = mem::r32(pc + 4), e = mem::r32(pc + 8); q && q < e && mem::range_mapped(q, 4); q += 4) {
        const u32 portal = mem::r32(q);
        float centre[3];
        if (portal < 0x10000 || !mem::range_mapped(portal, 8) || !read_vec(mem::r32(portal + 4) + 0x18, centre)) continue;
        if (frustum_culling::titan_station::is_exit_door(centre)) return mem::r8(portal) == 0;
    }
    return false;
}

// PortalCulling::updateViewCullingInternal(this, camera, sector, frustum): draws a room and follows its portals.
void on_visit_sector(cpu::Ctx& c) {
    if (!g_hide_titan_corridor) return;
    const u32 sec = c.reg(2);
    float lo[3], hi[3];
    if (sec < 0x10000 || !mem::range_mapped(sec, 4)) return;
    const u32 node = mem::r32(sec);
    if (read_vec(node + 0x28, lo) && read_vec(node + 0x38, hi) && frustum_culling::titan_station::is_corridor_room(lo, hi))
        cpu::skip_function(c, 0);
}

// Runs in PortalCulling::updateViewCulling immediately after createFrustum returns:
//   1. Shifts near/side/vertical frustum planes outward in world metres so geometry and
//      moving shadow casters beside or just behind the camera stay drawn.
//   2. If the third-person camera eye sits inside a different sector than the player body
//      (common across doorways/corners in widescreen), traverses the camera's sector too.
void on_frustum_ready(cpu::Ctx& c) {
    const u32 pc = c.reg(6), cam_sp = c.reg(4), frustum = c.reg(5);
    constexpr u32 kPlanesBytes = sizeof(frustum_culling::FrustumPlane) * frustum_culling::kPlaneCount;
    if (frustum >= 0x10000 && mem::range_mapped(frustum, kPlanesBytes)) {
        frustum_culling::FrustumPlane planes[frustum_culling::kPlaneCount];
        std::memcpy(planes, mem::host(frustum), kPlanesBytes);
        if (frustum_culling::pad_frustum_planes(planes) > 0)
            std::memcpy(mem::host(frustum), planes, kPlanesBytes);
    }
    g_hide_titan_corridor = false;
    if (!fn_update_view_culling_internal || pc < 0x10000 || cam_sp < 0x10000 || !mem::range_mapped(cam_sp, 4)) return;
    const u32 cam = mem::r32(cam_sp);
    if (cam < 0x10000 || !mem::range_mapped(cam + 8, 12)) return;
    const float eye[3] = {fval(cam + 8), fval(cam + 12), fval(cam + 16)};
    g_hide_titan_corridor = g_titan_station_level &&
                            frustum_culling::titan_station::on_station_side(g_cull_point, eye) &&
                            titan_exit_door_closed(pc);
    const u32 player_sec = mem::r32(pc + 0x24);
    for (u32 q = mem::r32(pc + 0x14), e = mem::r32(pc + 0x18); q < e; q += 4) {
        const u32 sec = mem::r32(q);
        if (!sec || sec == player_sec || sec < 0x10000 || !mem::range_mapped(sec, 4)) continue;
        const u32 node = mem::r32(sec);
        if (node < 0x10000 || !mem::range_mapped(node + 0x28, 0x1c)) continue;
        const float lo[3] = {fval(node + 0x28), fval(node + 0x2c), fval(node + 0x30)};
        const float hi[3] = {fval(node + 0x38), fval(node + 0x3c), fval(node + 0x40)};
        if (frustum_culling::point_in_aabb(eye, lo, hi))
            cpu::call(fn_update_view_culling_internal, {pc, cam_sp, sec, frustum});
    }
}

bool g_cull_lost = false;
void on_sector_found(cpu::Ctx& c) {
    read_vec(c.sp() + 0xb0, g_cull_point);
    if (c.reg(0)) {
        if (g_cull_lost) LOGI("culling: camera back inside a room");
        g_cull_lost = false;
        return;
    }
    u32 pc = c.reg(6), pt = c.sp() + 0xb0;
    float p[3] = {fval(pt), fval(pt + 4), fval(pt + 8)};
    u32 best = 0;
    float best_d = 1e30f;
    for (u32 q = mem::r32(pc + 0x14), e = mem::r32(pc + 0x18); q < e; q += 4) {
        u32 sec = mem::r32(q), box = mem::r32(sec) + 0x28;  // CullNode AABB min at +0x28, max at +0x38
        float d = 0;
        for (int k = 0; k < 3; k++) {
            float lo = fval(box + 4 * k), hi = fval(box + 16 + 4 * k);
            float o = p[k] < lo ? lo - p[k] : p[k] > hi ? p[k] - hi : 0;
            d += o * o;
        }
        if (d < best_d) {
            best_d = d;
            best = sec;
        }
    }
    if (!g_cull_lost)
        LOGW("culling: camera point %.2f %.2f %.2f is outside every room; using the nearest (%.2f away)", p[0], p[1],
             p[2], std::sqrt(best_d));
    g_cull_lost = true;
    if (best) c.set_reg(0, best);
}

}  // namespace

void set_level_override(const std::string& id) { g_level_override = id; }

bool level_exists(const std::string& id) {
    // With iPad assets the game gets the iPad's list, so a level added to the Android one is not there.
    static const std::vector<std::string> ids = [] {
        const std::string path = "published/data/level_index.sb";
        const auto ipad = survival::asset(path);
        return level_index::level_ids(ipad ? *ipad : read_file(hle::g_assets_dir + "/" + path));
    }();
    return ids.empty() || std::find(ids.begin(), ids.end(), id) != ids.end();  // (no list: let the game decide)
}

std::string drop_unknown_level_override() {
    if (g_level_override.empty() || level_exists(g_level_override)) return {};
    return std::exchange(g_level_override, {});
}

void play_page_sound() {
    static u32 swipe = guest::wstring("deadspace/ui/swipe");
    if (fn_play_sound) cpu::call(fn_play_sound, {swipe});
}
std::string current_level() { return g_current_level; }
bool loading_wait() { return g_loading_wait_ticks && SDL_GetTicks() - g_loading_wait_ticks < 200; }

bool main_menu_quit_added() { return g_main_menu_quit_added; }

// The iPad's double-size version of an interface atlas, if there is one and nothing better for the normal one.
std::shared_ptr<const std::vector<u8>> double_size_atlas(const std::string& p, const std::vector<u8>* once) {
    const std::string_view name = ui_atlas::name_of(p);
    if (name.empty() || !texpack::packs_enabled() || ipad_assets::directory().empty()) return nullptr;
    // The game asks for the length of a file and then opens it. These are large: make them once, and do not keep them.
    static std::mutex lock;
    static std::pair<std::string, std::shared_ptr<const std::vector<u8>>> made;
    std::lock_guard lk(lock);
    if (made.first == p) return std::exchange(made, {}).second;
    auto twice = read_file(ipad_assets::directory() + "/" + ui_atlas::double_size_file(name));
    if (twice.empty()) return nullptr;
    const std::vector<u8> android = once ? std::vector<u8>() : read_file(hle::g_assets_dir + "/" + p);
    if (!once) once = &android;
    ui_atlas::Atlas atlas;
    int corrected = 0;
    if (!ui_atlas::read(*once, atlas) || !ui_atlas::use_sizes_of(*once, twice, &corrected)) {
        LOGW("interface: the iPad's double-size %s does not match the game's; using the normal one", p.c_str());
        return nullptr;
    }
    for (const auto& page : atlas.pages)
        if (texpack::interface_page_has_better(once->data() + page.pixels, page.w, page.h)) {
            LOGI("interface: a texture pack replaces %s; not using the iPad's double-size one", p.c_str());
            return nullptr;
        }
    LOGI("interface: double-size %s from the iPad (%d of %d sprites resized to fit)", p.c_str(), corrected, int(atlas.sprites.size()));
    made = {p, std::make_shared<const std::vector<u8>>(std::move(twice))};
    return made.second;
}

std::shared_ptr<const std::vector<u8>> asset(const std::string& path) {
    std::string p = path;
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    if (auto s = custom_map::asset(p, [&] {
            const auto ipad = survival::asset(p);
            return ipad ? *ipad : read_file(hle::g_assets_dir + "/" + p);
        }))
        return s;
    const auto from_ipad = survival::asset(p);
    if (auto s = double_size_atlas(p, from_ipad.get())) return s;
    if (from_ipad) return from_ipad;
    if (const auto file = ipad_assets::overlay().find(p)) {
        auto bytes = read_file(*file);
        if (!bytes.empty()) return std::make_shared<const std::vector<u8>>(std::move(bytes));
        LOGW("iPad assets: cannot read %s", logging::display_path(*file).c_str());
        return nullptr;
    }
    bool layouts = p == "published/layoutdata/layouts.xml.sb";
    bool sound_base_file = p == "published/sounds/soundBase.sb";
    const char* lang = nullptr;
    for (const char* l : kLanguages)
        if (p == std::string("published/stringdata/") + l + "/deadspace.bin") lang = l;
    if (!layouts && !sound_base_file && !lang) return nullptr;

    auto set_pad_text_state = [&](const std::shared_ptr<const std::vector<u8>>& res) {
        if (!lang) return;
        g_pad_text_active.store((std::string(lang) == "en-us") && (res != nullptr), std::memory_order_relaxed);
    };

    std::lock_guard lk(g_asset_lock);
    auto it = g_assets.find(p);
    if (it != g_assets.end()) {
        set_pad_text_state(it->second);
        return it->second;
    }
    std::shared_ptr<const std::vector<u8>> result;
    if (sound_base_file) {
        std::vector<sound_base::Record> records;
        if (sound_base::parse(read_file(hle::g_assets_dir + "/" + p), records)) {
            auto exists = [](const std::string& rel) {
                std::error_code ec;
                return std::filesystem::is_regular_file(host_file::path(hle::g_assets_dir + "/" + rel), ec);
            };
            auto r = sound_base::patch_dialogue_chains(records, exists);
            if (r.modified) {
                result = std::make_shared<const std::vector<u8>>(sound_base::serialize(records));
                LOGI("soundBase: repaired %u dialogue chain(s), added %u orphan VO entry(s)",
                     unsigned(r.chains_linked), unsigned(r.records_added));
            }
        }
        if (!result) LOGW("could not patch %s; serving the original", p.c_str());
    } else {
        sbin::Database db;
        if (db.parse(read_file(hle::g_assets_dir + "/" + p))) {
            bool ok = layouts ? patch_layouts(db) : patch_strings(db, lang);
            if (ok) result = std::make_shared<const std::vector<u8>>(db.serialize());
        }
        if (!result) LOGW("could not patch %s; serving the original", p.c_str());
    }
    g_assets[p] = result;
    set_pad_text_state(result);
    return result;
}

void append_asset_list(const std::string& dir, std::vector<std::string>& names) {
    std::string p = dir;
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    while (!p.empty() && p.back() == '/') p.pop_back();
    if (p == "published/maps") survival::append_map_listings(names);
    ipad_assets::overlay().add_to_listing(p, names);
}

void install() {
    solver::install_joint_row_clear();
    headless_damage::install();
    pickup_label::install(g_config.screen_h);
    pickup_label::install_panels();
    custom_map::install();
    attack_range::install();
    if (!floor_step::install()) LOGW("floor steps: unrecognized game code; steps and slopes can hold the player up at high frame rates");
    kinesis_hold::install();
    if (!weapon_cooldowns::install()) LOGW("weapon cooldowns: unrecognized game code; all guns share one cooldown");
    if (!fire_mode_switch::install()) LOGW("fire modes: unrecognized game code; the Ripper ignores Alt Fire while it is switching, and a shot skips the switch");
    if (!achievement_popup::install()) LOGW("achievement popup: unrecognized game code; it keeps its size in pixels");
    if (!room_fog::install()) LOGW("room fog: unrecognized game code; rooms beyond an open one can go dark on the way to them");
    if (!ripper_blade::install()) LOGW("ripper blade: unrecognized game code; a body can push the blade through the floor");
    if (!subtitle_defaults::install()) LOGW("subtitle defaults: unrecognized game code; defaults unchanged");
    if (native_audio::requested()) {
        if (!native_audio::install()) LOGW("native audio: unavailable; falling back to legacy audio");
    } else {
        LOGI("audio: legacy guest EAAudioCore mode requested (--legacy-audio)");
    }
    if (!native_audio::active()) {
        if (!audio_voices::install()) LOGW("audio voices: unrecognized game code; voice limit unchanged");
        native_audio::install_voice_volume();
        if (ipad_assets::overlay().ipad_only_files())
            LOGI("audio: the Heavy Pulse Rifle's sounds are in the iPad's banks, which only the native audio player can read");
    }
    if (!unlock_hard::install()) LOGW("unlock-hard: unrecognized game code; Hard difficulty unchanged");
    if (!nightmare_mode::install()) LOGW("nightmare-mode: unrecognized game code; Nightmare difficulty unchanged");
    if (!ng_plus_difficulty::install())
        LOGW("ng-plus-difficulty: unrecognized game code; New Game+ difficulty selector unchanged");
    g_rig_credits_ready = rig_credits::install();
    g_rig_story_ready = rig_story::install();
    // GameObjectPlayable::onUpdate shows the navigation line by itself after the player has been idle for
    // a while (which also tilts the camera down). Skip that: the line only appears when asked for.
    if (!patch_insn(0x19b9b0, 0xda000014, 0xea000014)) LOGW("idle navigation line: not patched");
    if (u32 ll = elf::find("_ZN11Application9loadLevelERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEi"))
        cpu::hook_entry(ll, "Application::loadLevel", on_load_level);
    fn_play_sound = elf::find("_ZN2im12SoundManager9playSoundERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    fn_set_tut = elf::find("_ZN12TutorialAnim15setTutorialTextERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEES6_");
    if (fn_set_tut) cpu::hook_entry(fn_set_tut, "TutorialAnim::setTutorialText", on_set_tutorial_text);
    fn_wstring_assign = elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE6assignEPKwS5_");
    if (u32 f = elf::find("_ZN3Hud24renderHUDStompSlashSwipeERN2im14SpriteGraphicsE")) {
        if (!cpu::hook_entry(f, "Hud::renderHUDStompSlashSwipe", on_render_stomp_slash_swipe))
            LOGW("control prompts: cannot hook Hud::renderHUDStompSlashSwipe");
    }
    for (size_t i = 0; i < std::size(kObjectHintSites); i++)
        if (u32 f = elf::find(kObjectHintSites[i].sym)) g_object_hint_sites[i] = f + kObjectHintSites[i].ret;
    if (u32 f = elf::find("_ZN9GameWorld10addEnvFlagEi")) {
        if (!cpu::hook_entry(f, "GameWorld::addEnvFlag", on_add_env_flag))
            LOGW("control prompts: cannot hook GameWorld::addEnvFlag");
    }
    if (u32 f = elf::find("_ZN3Hud14renderHUDSwipeERN2im14SpriteGraphicsEffffia")) {
        if (!cpu::hook_entry(f, "Hud::renderHUDSwipe", on_render_hud_swipe))
            LOGW("control prompts: cannot hook Hud::renderHUDSwipe");
    }
    if (u32 f = elf::find("_ZNK2im11StringTable17getStringIfExistsERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEERS4_")) {
        if (!fn_wstring_assign || !cpu::hook_entry(f, "im::StringTable::getStringIfExists", on_get_string))
            LOGW("control prompts: dynamic prompt hook unavailable; using startup base prompts");
    }
    // the loading screen that waits for a tap: noted while it runs, so any key can stand in for the tap
    if (u32 f = elf::find("_ZN16LayerLoadingWait6updateEi"))
        cpu::hook_entry(f, "LayerLoadingWait::update", [](cpu::Ctx&) { g_loading_wait_ticks = SDL_GetTicks(); });
    if (u32 f = elf::find("_ZN23btDiscreteDynamicsWorld14stepSimulationEfif")) {
        auto on_bullet_step = [](cpu::Ctx& c) {
            const u32 world = c.arg(0);
            if (!world || !mem::range_mapped(world + high_fps_physics::kBulletLocalTimeOffset, 4)) return;
            float time_step = 0.0f, fixed_time_step = 0.0f, local_time = 0.0f;
            const u32 r1 = c.arg(1), r3 = c.arg(3);
            const u32 lt_bits = mem::r32(world + high_fps_physics::kBulletLocalTimeOffset);
            std::memcpy(&time_step, &r1, 4);
            std::memcpy(&fixed_time_step, &r3, 4);
            std::memcpy(&local_time, &lt_bits, 4);
            const int max_sub_steps = int(s32(c.arg(2)));
            const auto plan = high_fps_physics::plan_bullet_step(time_step, max_sub_steps, fixed_time_step, local_time);
            if (!plan.adjusted) return;
            if (plan.clear_local_time) mem::w32(world + high_fps_physics::kBulletLocalTimeOffset, 0u);
            u32 ts_bits = 0, fx_bits = 0;
            std::memcpy(&ts_bits, &plan.time_step, 4);
            std::memcpy(&fx_bits, &plan.fixed_time_step, 4);
            c.set_reg(1, ts_bits);
            c.set_reg(2, u32(plan.max_sub_steps));
            c.set_reg(3, fx_bits);
        };
        if (cpu::hook_entry(f, "btDiscreteDynamicsWorld::stepSimulation", on_bullet_step))
            LOGI("physics: Bullet advances by the time of each frame");
    }
    if (u32 f_jump = elf::find("_ZN18GameObjectPlayable13updateJumpingEi"),
        f_move = elf::find("_ZN10GameObject13aiMoveTowardsEifRK9btVector3f");
        f_jump && f_move) {
        static u32 g_zero_g_jump_player = 0;
        static u32 g_zero_g_jump_state = high_fps_physics::kJumpStateIdle;
        static high_fps_physics::ZeroGJumpArrival g_zero_g_jump_arrival;

        auto on_update_jumping = [](cpu::Ctx& c) {
            const u32 player = c.arg(0);
            if (!player || !mem::range_mapped(player + high_fps_physics::kPlayerJumpStateOffset, 4)) {
                g_zero_g_jump_player = 0;
                g_zero_g_jump_state = high_fps_physics::kJumpStateIdle;
                g_zero_g_jump_arrival.reset();
                return;
            }
            const u32 state = mem::r32(player + high_fps_physics::kPlayerJumpStateOffset);
            g_zero_g_jump_player = player;
            g_zero_g_jump_state = state;
            if (!high_fps_physics::is_tracked_jump_state(state)) g_zero_g_jump_arrival.reset();
        };

        auto on_ai_move_towards = [](cpu::Ctx& c) {
            const u32 obj = c.arg(0);
            if (!obj || obj != g_zero_g_jump_player) return;
            const u32 state = g_zero_g_jump_state;
            if (!high_fps_physics::is_tracked_jump_state(state)) return;
            const u32 target_ptr = c.arg(3);
            const u32 expected_target =
                obj + (state == high_fps_physics::kJumpStateFlight ? high_fps_physics::kPlayerJumpFlightTargetOffset
                                                                   : high_fps_physics::kPlayerJumpLandTargetOffset);
            if (target_ptr != expected_target) return;
            if (!mem::range_mapped(obj + high_fps_physics::kPlayerFlagsOffset, 4) ||
                !mem::range_mapped(obj + high_fps_physics::kPlayerBodyOffset, 4) ||
                !mem::range_mapped(target_ptr, 12))
                return;
            // Only adjust direct-stepped zero-G jump calls (tolerance == 0, non-planar, non-stasis).
            const u32 sp = c.reg(13);
            if (!mem::range_mapped(sp, 4)) return;
            float tol = 0.0f;
            const u32 tol_bits = mem::r32(sp);
            std::memcpy(&tol, &tol_bits, 4);
            if (tol != 0.0f) return;
            const u32 flags = mem::r32(obj + high_fps_physics::kPlayerFlagsOffset);
            if ((flags & (high_fps_physics::kFlagGroundConstrained | high_fps_physics::kFlagStasis)) != 0) return;
            const u32 body = mem::r32(obj + high_fps_physics::kPlayerBodyOffset);
            if (!body || !mem::range_mapped(body + high_fps_physics::kBodyOriginOffset, 12)) return;

            float pos[3]{}, tgt[3]{}, speed = 0.0f;
            const u32 speed_bits = c.arg(2);
            std::memcpy(&speed, &speed_bits, 4);
            std::memcpy(pos, mem::host(body + high_fps_physics::kBodyOriginOffset), 12);
            std::memcpy(tgt, mem::host(target_ptr), 12);
            const float dx = tgt[0] - pos[0], dy = tgt[1] - pos[1], dz = tgt[2] - pos[2];
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const int dt_ms = int(s32(c.arg(1)));
            bool ready_to_complete = true;
            if (state == high_fps_physics::kJumpStateLanding) {
                bool anim_done = true;
                if (mem::range_mapped(obj + high_fps_physics::kPlayerVisualOffset, 4)) {
                    const u32 visual = mem::r32(obj + high_fps_physics::kPlayerVisualOffset);
                    if (visual && mem::range_mapped(visual + high_fps_physics::kVisualAnimPlayerOffset, 4)) {
                        const u32 anim = mem::r32(visual + high_fps_physics::kVisualAnimPlayerOffset);
                        if (anim && mem::range_mapped(anim + high_fps_physics::kAnimPlayerFlagsOffset, 4))
                            anim_done = (mem::r32(anim + high_fps_physics::kAnimPlayerFlagsOffset) &
                                         high_fps_physics::kAnimFlagPlaying) == 0u;
                    }
                }
                bool oriented = true;
                if (mem::range_mapped(body + high_fps_physics::kBodyUpXOffset, 4) &&
                    mem::range_mapped(body + high_fps_physics::kBodyUpYOffset, 4) &&
                    mem::range_mapped(body + high_fps_physics::kBodyUpZOffset, 4) &&
                    mem::range_mapped(obj + high_fps_physics::kPlayerJumpNormalOffset, 12)) {
                    float up[3]{}, nrm[3]{};
                    std::memcpy(&up[0], mem::host(body + high_fps_physics::kBodyUpXOffset), 4);
                    std::memcpy(&up[1], mem::host(body + high_fps_physics::kBodyUpYOffset), 4);
                    std::memcpy(&up[2], mem::host(body + high_fps_physics::kBodyUpZOffset), 4);
                    std::memcpy(nrm, mem::host(obj + high_fps_physics::kPlayerJumpNormalOffset), 12);
                    const float up_len = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
                    const float n_len = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                    if (up_len > high_fps_physics::kMinUnitVectorLen && n_len > high_fps_physics::kMinUnitVectorLen) {
                        const float dot = (up[0] * nrm[0] + up[1] * nrm[1] + up[2] * nrm[2]) / (up_len * n_len);
                        oriented = dot >= high_fps_physics::kJumpOrientReadyDot;
                    }
                }
                ready_to_complete = anim_done && oriented;
            }
            const auto decision =
                g_zero_g_jump_arrival.evaluate(obj, state, target_ptr, dt_ms, speed, dist, ready_to_complete);
            if (!decision.snap) return;
            c.set_reg(1, u32(decision.dt_ms));
            LOGI("[zero-g] completed stalled jump %s arrival (dist=%.3fm, dt=%dms->%dms)",
                 state == high_fps_physics::kJumpStateFlight ? "flight" : "landing", dist, dt_ms, decision.dt_ms);
        };

        if (cpu::hook_entry(f_jump, "GameObjectPlayable::updateJumping", on_update_jumping) &&
            cpu::hook_entry(f_move, "GameObject::aiMoveTowards", on_ai_move_towards)) {
            LOGI("zero-g: high-FPS jump landing arrival guard active");
        }
    }
    if (!zero_g_jump::install()) LOGW("zero-g: unrecognized game code; a walking player slides when a jump begins");
    bullet_world_guard::install();
    floor_drop_fixes::install();
    // Silence bogus "Health Low" / "Health Critical" voice cues during save/NG+ load:
    // GameObjectPlayable::fromSerialized restores saved health via setHealth(saved, false)
    // right after init() sets health to 100% (and right before NG+ resets it back to 100%).
    if (const u32 f_set_health = elf::find("_ZN18GameObjectPlayable9setHealthEfa"),
        f_from_ser = elf::find("_ZN18GameObjectPlayable14fromSerializedERN2im13serialization6ObjectEN8SaveGame8SaveTypeE");
        f_set_health && f_from_ser) {
        static u32 g_health_restore_lr = 0;
        const u32 site = f_from_ser + 0x11c8u;  // 0x19d508: mov r2, #0; bl setHealth
        if (mem::range_mapped(site, 8) && mem::r32(site) == 0xe3a02000u && mem::r32(site + 4) == 0xebffc630u) {
            g_health_restore_lr = site + 8u;
            if (cpu::hook_entry(f_set_health, "GameObjectPlayable::setHealth", [](cpu::Ctx& c) {
                    if (c.lr() == g_health_restore_lr) c.set_reg(2, 1u);  // silent = true
                })) {
                LOGI("audio fix: silenced low-health voice cue during save/NG+ load");
            }
        }
    }
    // PortalCulling::updateViewCulling, after its updateCurrentSector call (this exact build)
    const u32 fn_update_view_culling =
        elf::find("_ZN13PortalCulling17updateViewCullingERKN5eastl10shared_ptrI16CameraControllerNS0_9allocatorENS0_"
                  "17smart_ptr_deleterIS2_EEEE");
    if (fn_update_view_culling == mem::ELF_BASE + 0x44f0c &&
        mem::r32(mem::ELF_BASE + 0x44fd8) == 0xE3500000 && mem::r32(mem::ELF_BASE + 0x44fdc) == 0xE5860024)
        cpu::hook_entry(mem::ELF_BASE + 0x44fd8, "PortalCulling::updateViewCulling (sector)", on_sector_found);
    else
        LOGW("culling: updateViewCulling not as expected; lost-room fallback disabled");

    // Widescreen frustum overscan + outward world-space plane padding + camera-sector traversal
    const u32 fn_frustum_ctor = elf::find("_ZN7FrustumC1EP16CameraControllerRK9btVector3S4_");
    fn_update_view_culling_internal =
        elf::find("_ZN13PortalCulling25updateViewCullingInternalERKN5eastl10shared_ptrI16CameraControllerNS0_9allocator"
                  "ENS0_17smart_ptr_deleterIS2_EEEEP6SectorRK7Frustum");
    const bool frustum_ctor_hooked = fn_frustum_ctor && cpu::hook_entry(fn_frustum_ctor, "Frustum::Frustum", on_frustum_ctor);
    const bool frustum_ready_hooked =
        fn_update_view_culling == mem::ELF_BASE + 0x44f0c &&
        mem::r32(mem::ELF_BASE + 0x44ff8) == 0xE1A00006 && mem::r32(mem::ELF_BASE + 0x44ffc) == 0xE1A01004 &&
        cpu::hook_entry(mem::ELF_BASE + 0x44ff8, "PortalCulling::updateViewCulling (frustum)", on_frustum_ready);
    if (!frustum_ready_hooked || !fn_update_view_culling_internal ||
        !cpu::hook_entry(fn_update_view_culling_internal, "PortalCulling::updateViewCullingInternal", on_visit_sector))
        LOGW("culling: rooms cannot be skipped; the corridor beside the 06_titan_01 tram stays visible");
    if (frustum_ctor_hooked && frustum_ready_hooked)
        LOGI("culling: widescreen frustum padding (+%.0f%% horiz, +%.1fm side/near) and camera-sector traversal active",
             frustum_culling::kOverscanX * 100.0f, frustum_culling::kSidePadMeters);
    else
        LOGW("culling: widescreen frustum hooks incomplete (ctor=%d ready=%d)", frustum_ctor_hooked, frustum_ready_hooked);
}

void frame() { refresh_tutorial_text(); }

}  // namespace patches
