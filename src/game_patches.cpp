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
#include "native_skinning.h"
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
#include "options_paging.h"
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
// Anti-aliasing choices: label string id and sample count
struct AaChoice {
    const char* id;
    int samples;
};
const AaChoice kAa[] = {{"AA_OFF", 0}, {"AA_2X", 2}, {"AA_4X", 4}, {"AA_8X", 8}};

struct Lang {
    const char* dir;
    const char* label;  // "Anti-Aliasing"
    const char* off;    // "Off"
};
const Lang kLangs[] = {
    {"en-us", "Anti-Aliasing", "Off"},          {"de-de", "Kantenglättung", "Aus"},
    {"fr-fr", "Anticrénelage", "Désactivé"},     {"it-it", "Anti-aliasing", "Disattivato"},
    {"es-es", "Antialiasing", "Desactivado"},    {"ru-ru", "Сглаживание", "Выкл."},
    {"ja-jp", "アンチエイリアス", "オフ"},        {"ko-kr", "안티 앨리어싱", "끄기"},
    {"zh-cn", "抗锯齿", "关"},
};

// Port option rows. They sit on two category pages after the game's own three: "Graphics" and
// "Controls". A category page holds all of its rows one under the other and scrolls vertically.
struct PortRow {
    std::string key;    // entity names BTN_PORT_<key>; label id OPTIONS_PORT_<key>
    std::string label;  // English label (all languages)
    bool slider;
    int bind;           // input binding index, or -1
    int page;           // 1 = General, 4 = Graphics, 5 = Controls, 6 = Controller
    int row;            // position on that page, from the top
};
struct FpsChoice {
    const char* id;
    const char* label;
    int limit;  // 0 = unlimited
};
constexpr FpsChoice kFpsChoices[] = {
    {"PORT_FPS_30", "30", 30},
    {"PORT_FPS_60", "60", 60},
    {"PORT_FPS_72", "72", 72},
    {"PORT_FPS_90", "90", 90},
    {"PORT_FPS_120", "120", 120},
    {"PORT_FPS_144", "144", 144},
    {"PORT_FPS_240", "240", 240},
    {"PORT_FPS_OFF", "Unlimited", 0},
};
constexpr int kDefaultFpsChoice = 1;  // 60 FPS
constexpr int kGamePages = 3, kPageGeneral = 1, kPageGraphics = 4, kPageControls = 5, kPageController = 6;
constexpr float kRowPitch = 37.0f, kRowTop = 19.0f, kRowScale = 0.8f;  // layout units (the game spaces its rows 60 apart)
constexpr float kGeneralPitch = 34.0f;  // five rows where the game has three
const std::vector<PortRow>& port_rows() {
    static const std::vector<PortRow> rows = [] {
        std::vector<PortRow> r = {{"VOICE_VOLUME", "Voices", true, -1, kPageGeneral, 0},  // (below Sound FX)
                                  {"HEADPHONE_3D", "Headphone 3D", false, -1, kPageGeneral, 0},
                                  {"RENDERER", "Renderer", false, -1, kPageGraphics, 0},
                                  {"TEXFILTER", "Texture Filtering", false, -1, kPageGraphics, 0},
                                  {"BLOOM", "Bloom", false, -1, kPageGraphics, 0},
                                  {"SHARPEN", "Sharpening", false, -1, kPageGraphics, 0},
                                  {"AO", "Ambient Occlusion", false, -1, kPageGraphics, 0},
                                  {"DLIGHTS", "Dynamic Lights", false, -1, kPageGraphics, 0},
                                  {"SPECULAR", "Specular Highlights", false, -1, kPageGraphics, 0},
                                  {"SHADOWS", "Shadows", false, -1, kPageGraphics, 0},
                                  {"LIGHT_SHADOWS", "Light Shadows", false, -1, kPageGraphics, 0},
                                  {"LIGHT_CONTRAST", "Light Contrast", false, -1, kPageGraphics, 0},
                                  {"TEXPACKS", "Texture Packs (Restart)", false, -1, kPageGraphics, 0},
                                  {"VIGNETTE", "Vignette", false, -1, kPageGraphics, 0},
                                  {"VSYNC", "V-Sync", false, -1, kPageGraphics, 0},
                                  {"FPS_LIMIT", "Frame Rate Limit", false, -1, kPageGraphics, 0},
                                  {"SHOW_FPS", "Show FPS", false, -1, kPageGraphics, 0},
                                  {"MOUSE_SENS", "Mouse Sensitivity", true, -1, kPageControls, 0},
                                  {"SMOOTHING", "Mouse Smoothing", false, -1, kPageControls, 0},
                                  {"FREE_LOOK", "Free Look (Standing)", false, -1, kPageControls, 0},
                                  {"COMBINE_KINESIS", "Combine Kinesis/Interact", false, -1, kPageControls, 0},
                                  {"MELEE_SOUND", "Melee/Stomp Sound", false, -1, kPageControls, 0},
                                  {"MELEE_ARROW", "Melee/Stomp Arrow", false, -1, kPageControls, 0}};
        for (int i = 0; i < input::binding_count(); i++)
            r.push_back({"BIND_" + std::to_string(i), input::binding(i).label, false, i, kPageControls, 0});
        r.push_back({"RESET_BINDS", "Reset Controls", false, -1, kPageControls, 0});
        // controller page: stick sensitivity, combined kinesis/interact toggle, remappable buttons, reset
        r.push_back({"PAD_SENS", "Stick Sensitivity", true, -1, kPageController, 0});
        r.push_back({"PAD_COMBINE_KINESIS", "Combine Kinesis/Interact", false, -1, kPageController, 0});
        for (int i = 0; i < input::pad_binding_count(); i++)
            r.push_back({"PADBIND_" + std::to_string(i), input::binding(input::kPadBindBase + i).label, false, input::kPadBindBase + i, kPageController, 0});
        r.push_back({"PAD_RESET", "Reset Controller", false, -1, kPageController, 0});
        int n[8] = {};
        n[kPageGeneral] = 1;
        n[kPageGraphics] = 1;  // (the first Graphics row is Anti-Aliasing, a widget of its own)
        for (auto& x : r) x.row = n[x.page]++;
        return r;
    }();
    return rows;
}
int page_count() { return kPageController; }
int rows_on_page(int page) {
    int n = 0;
    for (auto& r : port_rows()) n += r.page == page;
    if (page == kPageGraphics) n++;  // Anti-Aliasing
    return n;
}
// height of a category page's content, layout units
float page_height(int page) { return kRowTop + kRowPitch * float(rows_on_page(page)) + 14.0f; }
const char* page_title(int page) {
    static const char* t[] = {"", "General", "Game", "Camera", "Graphics", "Controls", "Controller"};
    return page >= 1 && page <= 6 ? t[page] : "";
}
std::string key_text_id(int code, input::PadFamily family) {
    if (code <= 0) return "PORT_DASH";
    if (code < input::kPadCode) return "PORT_KEY_" + std::to_string(code);
    if (family == input::PadFamily::playstation) return "PORT_KEY_PS_" + std::to_string(code);
    if (family == input::PadFamily::ps3) return "PORT_KEY_PS3_" + std::to_string(code);
    return "PORT_KEY_XBOX_" + std::to_string(code);
}

// Mouse sensitivity slider: 0..1 maps linearly to 10%..300%
constexpr int kSensMin = 10, kSensMax = 300;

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

// Adds rows to layouts.xml.sb. Each row is a copy of a game row layout ("Look Sensitivity"
// slider = UI_HEADER_OPTIONS8, "Invert Y Axis" selector = UI_HEADER_OPTIONS9) with its own
// entity names and label, placed in both options panes (main menu and pause menu):
//   - "Anti-Aliasing" under "Invert Y Axis" on page 3
//   - the port rows on pages 4+ (pages are 480 units apart, rows 60 apart)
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
    auto clone_array = [&](size_t arr, float dx, float dy, float k = 1.0f) -> s32 {
        u32 n = db.array_count(arr), stride = db.array_stride(arr);
        std::vector<u8> d(db.body(arr), db.body(arr) + size_t(n) * stride);
        for (u32 i = 0; i < n; i++) {
            u8* v = &d[i * stride];
            put<float>(v + o_x, get<float>(v + o_x) * k + dx);
            put<float>(v + o_y, get<float>(v + o_y) * k + dy);
        }
        return s32(db.add_array(db.array_elem_type(arr), db.array_struct(arr), n, d));
    };
    auto first_vertex = [&](const u8* e, int off) {
        s32 v = get<s32>(e + o_verts);
        return v < 0 ? 0.0f : get<float>(db.body(size_t(v)) + off);
    };

    long row8 = find_layout("UI_HEADER_OPTIONS8"), row9 = find_layout("UI_HEADER_OPTIONS9");
    if (row8 < 0 || row9 < 0 || find_layout("UI_HEADER_OPTIONS10") >= 0) return false;

    // 1. row layouts: copies of a template row with "SENSITIVITY" / "INVERT_Y" in its entity
    //    names replaced, and its label text id swapped
    auto make_row = [&](long tmpl, const std::string& old_key, const std::string& new_key, const std::string& label_id,
                        const std::string& layout_id, float scale, bool is_slider_row) -> s32 {
        size_t ents = entities(size_t(tmpl));
        u32 n = db.array_count(ents);
        std::vector<u8> row(db.body(ents), db.body(ents) + size_t(n) * esize);
        for (u32 i = 0; i < n; i++) {
            u8* e = &row[i * esize];
            std::string name = db.string(get<u16>(e + o_name));
            if (name == "HEADER_" + old_key && !label_id.empty()) put<u16>(e + o_str, db.add_string(label_id));
            if (auto k = name.find(old_key); k != std::string::npos) name.replace(k, old_key.size(), new_key);
            put<u16>(e + o_name, db.add_string(name));
            s32 v = get<s32>(e + o_verts);
            // A scaled row shrinks toward its origin (the right end of a selector row, the left end of a
            // slider row): shift it so both kinds stay centred on the same column. The slider itself moves
            // a little further right, clear of its label (text does not shrink).
            float dx = scale == 1.0f ? 0.0f : (is_slider_row ? 1.0f : -1.0f) * 338.0f * (1.0f - scale) * 0.5f;
            if (scale != 1.0f && is_slider_row && db.string(get<u16>(e + o_name)) == "BTN_" + new_key) dx += 22.0f;
            if (v >= 0) put<s32>(e + o_verts, clone_array(size_t(v), dx, 0, scale));
        }
        s32 row_ents = s32(db.add_array(16, u16(s_entity), n, row));
        std::vector<u8> lay(size_t(lsize), 0);
        put<u16>(&lay[size_t(o_id)], db.add_string(layout_id));
        put<s32>(&lay[size_t(o_ents)], row_ents);
        return s32(db.add_struct_object(u16(s_layout), lay));
    };
    std::vector<s32> new_layouts;
    new_layouts.push_back(make_row(row9, "INVERT_Y", "ANTI_ALIASING", "OPTIONS_ANTI_ALIASING", "UI_HEADER_OPTIONS10", kRowScale, false));
    for (auto& r : port_rows())
        new_layouts.push_back(make_row(r.slider ? row8 : row9, r.slider ? "SENSITIVITY" : "INVERT_Y", "PORT_" + r.key,
                                       "OPTIONS_PORT_" + r.key, "UI_HEADER_PORT_" + r.key, kRowScale, r.slider));
    // The General page's own rows, scaled down the same way to make room for Voices. The third is Language in the main
    // menu and Brightness in the pause menu.
    struct GeneralRow {
        const char *key, *layout;
        bool slider;
        int row;
        bool ready;
    };
    GeneralRow general_rows[] = {{"SFX", "UI_HEADER_OPTIONS1", true, 0, false},
                                 {"MUSIC", "UI_HEADER_OPTIONS2", true, 3, false},
                                 {"LANGUAGE", "UI_HEADER_OPTIONS3", false, 4, false},
                                 {"BRIGHTNESS", "UI_HEADER_OPTIONS6", true, 4, false}};
    for (GeneralRow& r : general_rows) {
        const long original = find_layout(r.layout);
        if (original < 0) continue;
        new_layouts.push_back(make_row(original, r.key, r.key, "", std::string("UI_HEADER_PORT_") + r.key, kRowScale, r.slider));
        r.ready = true;
    }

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

    // 2. register them in the list of all layouts (the object array that contains row 9)
    for (size_t i = 0; i < db.object_count(); i++) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != 15) continue;
        u32 n = db.array_count(i);
        std::vector<u8> d(db.body(i), db.body(i) + size_t(n) * 4);
        bool has = false;
        for (u32 k = 0; k < n; k++) has |= get<s32>(&d[k * 4]) == s32(row9);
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

    // 3. place the rows in the main menu and pause menu options panes
    int added = 0;
    for (const char* pane : {"UI_OPTIONS_PANE", "HUD_OPTIONS_PANE"}) {
        long p = find_layout(pane);
        if (p < 0) continue;
        size_t arr = entities(size_t(p));
        u32 n = db.array_count(arr);
        std::vector<u8> d(db.body(arr), db.body(arr) + size_t(n) * esize);
        // The last page only spaces two rows; move them up so three fit the scroll window
        // (same 60-unit spacing as the other pages).
        const float kShift = -26.0f;
        long slider = -1, invert = -1;
        for (u32 i = 0; i < n; i++) {
            u8* e = &d[i * esize];
            std::string name = db.string(get<u16>(e + o_name));
            for (const GeneralRow& r : general_rows) {
                if (!r.ready || name != std::string("BTN_") + r.key) continue;
                const float y = kRowTop + kGeneralPitch * float(r.row);
                put<s32>(e + o_verts, clone_array(size_t(get<s32>(e + o_verts)), 0, y - first_vertex(e, o_y)));
                put<u16>(e + o_lay, db.add_string(std::string("UI_HEADER_PORT_") + r.key));
            }
            if (name != "BTN_SENSITIVITY" && name != "BTN_INVERT_Y") continue;
            put<s32>(e + o_verts, clone_array(size_t(get<s32>(e + o_verts)), 0, kShift));
            (name == "BTN_INVERT_Y" ? invert : slider) = long(i);
        }
        if (invert < 0 || slider < 0) continue;
        const std::vector<u8> tmpl_toggle(d.begin() + invert * esize, d.begin() + (invert + 1) * esize);
        const std::vector<u8> tmpl_slider(d.begin() + slider * esize, d.begin() + (slider + 1) * esize);
        // page 3 rows sit at y 19 / 79 / 139 after the shift
        auto add_row = [&](bool is_slider, const std::string& name, const std::string& layout_id, int page, int row) {
            std::vector<u8> e = is_slider ? tmpl_slider : tmpl_toggle;
            float pitch = page > kGamePages ? kRowPitch : page == kPageGeneral ? kGeneralPitch : 60.0f;
            float dx = 480.0f * float(page - 3) + (page == kPageGeneral ? 2.0f : 0.0f), dy = kRowTop + pitch * float(row) - first_vertex(e.data(), o_y);
            put<u16>(&e[size_t(o_name)], db.add_string(name));
            put<u16>(&e[size_t(o_lay)], db.add_string(layout_id));
            put<s32>(&e[size_t(o_verts)], clone_array(size_t(get<s32>(&e[size_t(o_verts)])), dx, dy));
            d.insert(d.end(), e.begin(), e.end());
        };
        add_row(false, "BTN_ANTI_ALIASING", "UI_HEADER_OPTIONS10", kPageGraphics, 0);
        for (auto& r : port_rows()) add_row(r.slider, "BTN_PORT_" + r.key, "UI_HEADER_PORT_" + r.key, r.page, r.row);
        db.add_array(16, u16(s_entity), u32(d.size() / size_t(esize)), d);
        db.replace_with_last(arr);
        added++;
    }
    LOGI("menu patch: anti-aliasing and %zu port rows (%d pages) added to %d options panes", port_rows().size(),
         page_count(), added);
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
    if (survival_core::patch_menu_arrows(db, float(g_config.screen_w) / menu_nav::ui_scale(g_config.screen_h))) {
        LOGI("menu patch: side arrows placed on both Options screens");
    }
    return added > 0;
}

std::atomic<bool> g_pad_text_active{false};
std::atomic<input::SwipePromptContext> g_swipe_ctx{input::SwipePromptContext::struggle};
u32 fn_wstring_assign = 0;

// Adds the new text ids to a language's string table.
bool patch_strings(sbin::Database& db, const Lang& lang) {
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
        if (std::string(lang.dir) == "en-us") {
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
        add("OPTIONS_ANTI_ALIASING", lang.label);
        add("PORT_QUIT_GAME", "Quit");
        add("AA_OFF", lang.off);
        add("AA_2X", "2x");
        add("AA_4X", "4x");
        add("AA_8X", "8x");
        // port rows (English only)
        for (auto& r : port_rows()) add("OPTIONS_PORT_" + r.key, r.label);
        for (int code : input::bindable_codes()) {
            if (code < input::kPadCode) {
                add(key_text_id(code, input::PadFamily::xbox), input::code_name(code));
            } else {
                for (auto fam : {input::PadFamily::xbox, input::PadFamily::playstation, input::PadFamily::ps3})
                    add(key_text_id(code, fam), input::display_code_name(code, fam));
            }
        }
        add("PORT_PRESS_KEY", "Press...");
        add("PORT_DASH", "-");
        add("PORT_RESET", "Reset");
        add("PORT_LEGACY", "Legacy");
        add("PORT_16X", "16x");
        add("PORT_LOW", "Low");
        for (const auto& f : kFpsChoices) add(f.id, f.label);
        add("PORT_MEDIUM", "Medium");
        add("PORT_HIGH", "High");
        add("PORT_NATIVE", "Native");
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

// ---------------------------------------------------------------- options panel hooks
u32 fn_add_toggle = 0, fn_add_slider = 0, fn_set_index = 0, fn_add_option = 0, fn_set_pct = 0, fn_alloc_ctor = 0,
    fn_wstring_ctor = 0;
u32 g_panel = 0, g_panel_vtable = 0, g_selector = 0;
int g_shown_index = -1;

// widgets of the port rows on the current panel
struct PortWidget {
    u32 w = 0;
    int shown = -1;  // last seen selector index / slider percent
    int code = -1;   // last shown binding code (detects hotplug capability changes)
    u32 layout = 0;  // the row's im::layout::Layout, which holds its opacity
};
std::vector<PortWidget> g_port;
bool g_was_capturing = false;

// guest eastl wstring built by the game's own constructor (leaked; a few bytes per menu visit)
u32 make_wstring(const char* ascii) {
    static u32 alloc = 0, alloc_name = 0;
    if (!alloc) {
        alloc_name = mem::data_strdup("EASTL basic_string");
        alloc = mem::data_alloc(16);
        cpu::call(fn_alloc_ctor, {alloc, alloc_name});
    }
    size_t n = std::strlen(ascii);
    u32 text = mem::heap_alloc(u32(n * 2 + 2));
    for (size_t i = 0; i <= n; i++) mem::w16(text + u32(2 * i), u16(u8(ascii[i])));
    u32 s = mem::heap_alloc(32);
    std::memset(mem::host(s), 0, 32);
    cpu::call(fn_wstring_ctor, {s, text, alloc});
    return s;
}

int choice_for_samples(int samples) {
    int best = 0;
    for (int i = 0; i < 4; i++)
        if (kAa[i].samples <= samples) best = i;
    return best;
}

// Appends a widget for the named row to the panel; returns it (the panel's widget vector at
// +0x5c/+0x60 holds 12-byte shared_ptrs).
u32 add_widget(u32 panel, u32 fn, const std::string& name) {
    u32 before = mem::r32(panel + 0x60);
    cpu::call(fn, {panel, make_wstring(name.c_str())});
    u32 end = mem::r32(panel + 0x60);
    if (end == before) {
        LOGW("options: widget %s was not created", name.c_str());
        return 0;
    }
    return mem::r32(end - 12);
}

// Selector: options vector at +0xa0/+0xa4 (24-byte Option {int value; wstring text}), selected
// index at +0x9c. Replaces the options with the given text ids.
void set_options(u32 sel, const std::vector<std::string>& ids) {
    mem::w32(sel + 0xa4, mem::r32(sel + 0xa0));
    int value = 0;
    for (auto& id : ids) {
        u32 opt = mem::heap_alloc(24);
        u32 ws = make_wstring(id.c_str());
        mem::w32(opt, u32(value++));
        std::memcpy(mem::host(opt + 4), mem::host(ws), 20);
        cpu::call(fn_add_option, {sel, opt});
    }
}
void select(u32 sel, int idx) { cpu::call(fn_set_index, {sel, u32(idx)}); }
int selected(u32 sel) { return int(mem::r32(sel + 0x9c)); }

void show_binding(PortWidget& pw, int bind) {
    const int code = input::binding_code(bind);
    set_options(pw.w, {key_text_id(code, input::pad_family()), "PORT_PRESS_KEY"});
    select(pw.w, 0);
    pw.shown = 0;
    pw.code = code;
}

void sync_combine_kinesis_widgets() {
    const int idx = input::combine_kinesis() ? 1 : 0;
    for (size_t i = 0; i < port_rows().size() && i < g_port.size(); i++) {
        auto& r = port_rows()[i];
        if ((r.key == "COMBINE_KINESIS" || r.key == "PAD_COMBINE_KINESIS") && g_port[i].w) {
            select(g_port[i].w, idx);
            g_port[i].shown = idx;
        }
    }
}

input::PadFamily g_panel_pad_family = input::PadFamily::xbox;
bool g_panel_combine_kinesis = false;

int mouse_sens() { return std::clamp(settings::get_int("mouse_sensitivity", 100), kSensMin, kSensMax); }

void show_percent(u32 slider, int percent) {
    const float v = float(percent) / 100.0f;
    u32 bits;
    std::memcpy(&bits, &v, 4);
    cpu::call(fn_set_pct, {slider, bits});
}

// The Reset button puts the game's options back to their defaults; Voices and Headphone 3D sit among them.
constexpr int kDefaultVoiceVolume = 75;  // as Sound FX
void on_panel_reset(cpu::Ctx&) {
    native_audio::set_voice_volume(kDefaultVoiceVolume);
    native_audio::set_headphone_3d(false);
    for (size_t i = 0; i < port_rows().size() && i < g_port.size(); i++) {
        if (port_rows()[i].key == "HEADPHONE_3D" && g_port[i].w) {
            select(g_port[i].w, 0);
            g_port[i].shown = 0;
        }
        if (port_rows()[i].key != "VOICE_VOLUME" || !g_port[i].w) continue;
        show_percent(g_port[i].w, kDefaultVoiceVolume);
        g_port[i].shown = kDefaultVoiceVolume;
    }
}

// Leaving Options with Back undoes what was changed since it was opened, on the added pages as on the game's own.
struct OptionsOnOpen {
    std::vector<int> shown;  // of each port row
    int msaa_index = 0;
    std::vector<std::pair<std::string, std::string>> stored;  // setting and value; "" if it was not in the file
};
OptionsOnOpen g_on_open;
bool g_options_backed_out = false;  // until the panel is gone: undo pending, then ignore its widgets
bool g_undo_pending = false;

void remember_options() {
    g_on_open = {};
    for (const PortWidget& pw : g_port) g_on_open.shown.push_back(pw.shown);
    g_on_open.msaa_index = g_shown_index;
    std::vector<std::string> keys = {
        "msaa", "renderer", "anisotropy", "bloom", "sharpen", "ambient_occlusion", "dynamic_lights", "specular", "shadows",
        "light_shadows", "light_contrast", "texture_packs", "vignette", "vsync", "fps_limit", "show_fps", "mouse_sensitivity",
        "mouse_smoothing", "free_look", "combine_kinesis", "melee_sound", "melee_arrow", "pad_sensitivity", "voice_volume",
        "headphone_3d"};
    for (const PortRow& r : port_rows())
        if (r.bind >= 0) keys.push_back((r.bind >= input::kPadBindBase ? "padbind_" : "bind_") + std::string(input::binding(r.bind).key));
    for (const std::string& key : keys) g_on_open.stored.emplace_back(key, settings::get_string(key, ""));
}

// The game starts by comparing Sound FX with its old value from here.
u32 g_options_back_sites[2] = {};
void on_get_sfx_volume(cpu::Ctx& c) {
    if (!g_panel || (c.lr() != g_options_back_sites[0] && c.lr() != g_options_back_sites[1])) return;
    input::begin_capture(-1);
    g_undo_pending = g_options_backed_out = true;
}

void on_panel_init(cpu::Ctx& c) {
    u32 panel = c.reg(0);
    if (panel == g_panel) return;  // already augmented
    g_options_backed_out = false;
    u32 sel = add_widget(panel, fn_add_toggle, "BTN_ANTI_ALIASING");
    if (!sel) return;
    // Anti-aliasing: replace the default No/Yes with Off/2x/4x/8x (option value = samples)
    mem::w32(sel + 0xa4, mem::r32(sel + 0xa0));
    int maxs = hle::max_msaa();
    for (auto& ch : kAa) {
        if (ch.samples > maxs) continue;
        u32 opt = mem::heap_alloc(24);
        u32 ws = make_wstring(ch.id);
        mem::w32(opt, u32(ch.samples));
        std::memcpy(mem::host(opt + 4), mem::host(ws), 20);
        cpu::call(fn_add_option, {sel, opt});
    }
    int idx = choice_for_samples(hle::msaa_samples());
    select(sel, idx);
    g_panel = panel;
    g_panel_vtable = mem::r32(panel);
    g_selector = sel;
    g_shown_index = idx;
    g_panel_pad_family = input::pad_family();
    g_panel_combine_kinesis = input::combine_kinesis();

    // port rows
    g_port.assign(port_rows().size(), {});
    for (size_t i = 0; i < port_rows().size(); i++) {
        auto& r = port_rows()[i];
        auto& pw = g_port[i];
        pw.w = add_widget(panel, r.slider ? fn_add_slider : fn_add_toggle, "BTN_PORT_" + r.key);
        if (!pw.w) continue;
        if (r.key == "COMBINE_KINESIS" || r.key == "PAD_COMBINE_KINESIS") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = input::combine_kinesis() ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "PAD_SENS") {
            pw.shown = std::clamp(settings::get_int("pad_sensitivity", 100), kSensMin, kSensMax);
            float v = float(pw.shown - kSensMin) / float(kSensMax - kSensMin);
            u32 bits;
            std::memcpy(&bits, &v, 4);
            cpu::call(fn_set_pct, {pw.w, bits});
        } else if (r.key == "VOICE_VOLUME") {
            // From now on it has a value of its own: the row above changes Sound FX alone.
            pw.shown = native_audio::voice_volume();
            native_audio::set_voice_volume(pw.shown);
            show_percent(pw.w, pw.shown);
        } else if (r.key == "HEADPHONE_3D") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = native_audio::headphone_3d() ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "MOUSE_SENS") {
            pw.shown = mouse_sens();
            float v = float(pw.shown - kSensMin) / float(kSensMax - kSensMin);
            u32 bits;
            std::memcpy(&bits, &v, 4);
            cpu::call(fn_set_pct, {pw.w, bits});
        } else if (r.key == "BLOOM" || r.key == "SHARPEN" || r.key == "AO" || r.key == "DLIGHTS" || r.key == "SPECULAR" || r.key == "SHADOWS" || r.key == "LIGHT_CONTRAST") {  // native renderer only
            set_options(pw.w, {"AA_OFF", "PORT_LOW", "PORT_MEDIUM", "PORT_HIGH"});
            pw.shown = r.key == "BLOOM" ? render::bloom() : r.key == "AO" ? render::ao() : r.key == "DLIGHTS" ? render::lights_level() : r.key == "SPECULAR" ? render::specular() : r.key == "SHADOWS" ? render::shadows() : r.key == "LIGHT_CONTRAST" ? render::env_light() : render::sharpen();
            select(pw.w, pw.shown);
        } else if (r.key == "FPS_LIMIT") {
            std::vector<std::string> ids;
            ids.reserve(std::size(kFpsChoices));
            for (const auto& f : kFpsChoices) ids.emplace_back(f.id);
            set_options(pw.w, ids);
            int v = settings::get_int("fps_limit", 60);
            pw.shown = kDefaultFpsChoice;
            for (int j = 0; j < int(std::size(kFpsChoices)); j++)
                if (kFpsChoices[j].limit == v) pw.shown = j;
            select(pw.w, pw.shown);
        } else if (r.key == "VSYNC") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = settings::get_int("vsync", 1) ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "VIGNETTE") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = render::vignette() ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "TEXPACKS") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = settings::get_int("texture_packs", 1) ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "LIGHT_SHADOWS") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = render::light_shadows() ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "SHOW_FPS") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = settings::get_int("show_fps", 0) ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "MELEE_SOUND" || r.key == "MELEE_ARROW") {
            set_options(pw.w, {"NO", "YES"});
            pw.shown = settings::get_int(r.key == "MELEE_SOUND" ? "melee_sound" : "melee_arrow", 0) ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "TEXFILTER") {
            // anisotropy levels up to what the GPU offers (native renderer only)
            std::vector<std::string> ids = {"AA_OFF"};
            const char* names[] = {"AA_2X", "AA_4X", "AA_8X", "PORT_16X"};
            for (int lv = 2, i = 0; lv <= render::max_anisotropy() && i < 4; lv *= 2, i++) ids.push_back(names[i]);
            set_options(pw.w, ids);
            int idx = 0;
            for (int lv = render::anisotropy(); lv > 1; lv /= 2) idx++;
            pw.shown = std::min(idx, int(ids.size()) - 1);
            select(pw.w, pw.shown);
        } else if (r.key == "RENDERER") {
            set_options(pw.w, {"PORT_LEGACY", "PORT_NATIVE"});
            pw.shown = render::enabled() ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.key == "SMOOTHING" || r.key == "FREE_LOOK") {
            set_options(pw.w, {"NO", "YES"});  // the defaults are Yes, No
            pw.shown = settings::get_int(r.key == "SMOOTHING" ? "mouse_smoothing" : "free_look", r.key == "FREE_LOOK") ? 1 : 0;
            select(pw.w, pw.shown);
        } else if (r.bind >= 0) {
            show_binding(pw, r.bind);
        } else {  // reset
            set_options(pw.w, {"PORT_DASH", "PORT_RESET"});
            select(pw.w, 0);
            pw.shown = 0;
        }
    }
    remember_options();
}

void refresh_bindings() {
    for (size_t i = 0; i < port_rows().size(); i++)
        if (port_rows()[i].bind >= 0 && g_port[i].w) show_binding(g_port[i], port_rows()[i].bind);
}

// Puts a row's value (selector index, or percent for a slider) into effect and saves it. Not for bindings and resets.
void apply_row(const PortRow& r, int idx) {
    if (r.key == "VOICE_VOLUME") {
        native_audio::set_voice_volume(idx);
    } else if (r.key == "HEADPHONE_3D") {
        native_audio::set_headphone_3d(idx != 0);
    } else if (r.slider) {
        settings::set_int(r.key == "PAD_SENS" ? "pad_sensitivity" : "mouse_sensitivity", idx);
    } else if (r.key == "COMBINE_KINESIS" || r.key == "PAD_COMBINE_KINESIS") {
        input::set_combine_kinesis(idx != 0);
    } else if (r.key == "SMOOTHING") {
        settings::set_int("mouse_smoothing", idx ? 1 : 0);
    } else if (r.key == "FREE_LOOK") {
        settings::set_int("free_look", idx ? 1 : 0);
    } else if (r.key == "BLOOM") {
        render::set_bloom(idx);
        settings::set_int("bloom", render::bloom());
    } else if (r.key == "SHARPEN") {
        render::set_sharpen(idx);
        settings::set_int("sharpen", render::sharpen());
    } else if (r.key == "LIGHT_CONTRAST") {
        render::set_env_light(idx);
        settings::set_int("light_contrast", render::env_light());
    } else if (r.key == "VSYNC") {
        settings::set_int("vsync", idx ? 1 : 0);
        SDL_GL_SetSwapInterval(idx ? 1 : 0);
    } else if (r.key == "VIGNETTE") {
        render::set_vignette(idx != 0);
        settings::set_int("vignette", idx ? 1 : 0);
    } else if (r.key == "TEXPACKS") {  // (textures are replaced as they load: takes effect at the next start)
        settings::set_int("texture_packs", idx ? 1 : 0);
    } else if (r.key == "LIGHT_SHADOWS") {
        render::set_light_shadows(idx != 0);
        settings::set_int("light_shadows", idx ? 1 : 0);
    } else if (r.key == "SHADOWS") {
        render::set_shadows(idx);
        settings::set_int("shadows", render::shadows());
    } else if (r.key == "SPECULAR") {
        render::set_specular(idx);
        settings::set_int("specular", render::specular());
    } else if (r.key == "DLIGHTS") {
        render::set_lights(idx);
        settings::set_int("dynamic_lights", render::lights_level());
    } else if (r.key == "AO") {
        render::set_ao(idx);
        settings::set_int("ambient_occlusion", render::ao());
    } else if (r.key == "FPS_LIMIT") {
        settings::set_int("fps_limit", kFpsChoices[std::clamp(idx, 0, int(std::size(kFpsChoices)) - 1)].limit);
    } else if (r.key == "SHOW_FPS") {
        settings::set_int("show_fps", idx ? 1 : 0);
    } else if (r.key == "MELEE_SOUND" || r.key == "MELEE_ARROW") {
        settings::set_int(r.key == "MELEE_SOUND" ? "melee_sound" : "melee_arrow", idx ? 1 : 0);
    } else if (r.key == "TEXFILTER") {
        render::set_anisotropy(1 << idx);
        settings::set_int("anisotropy", render::anisotropy());
    } else if (r.key == "RENDERER") {
        if (render::available()) render::set_enabled(idx == 1);
        settings::set_string("renderer", render::enabled() ? "native" : "legacy");
    }
}

// Polls the port rows (main thread, once per frame).
void poll_port_rows() {
    bool capturing = input::capturing();
    if (g_was_capturing && !capturing) refresh_bindings();  // bound (others may have swapped) or cancelled
    g_was_capturing = capturing;
    // Controller hotplug can change button labels (Xbox vs PlayStation/PS3) or effective RIG button.
    const input::PadFamily cur_fam = input::pad_family();
    const bool cur_combine = input::combine_kinesis();
    if (cur_fam != g_panel_pad_family || cur_combine != g_panel_combine_kinesis) {
        g_panel_pad_family = cur_fam;
        g_panel_combine_kinesis = cur_combine;
        sync_combine_kinesis_widgets();
        if (!capturing) refresh_bindings();
    }
    for (size_t i = 0; i < port_rows().size(); i++) {
        auto& r = port_rows()[i];
        auto& pw = g_port[i];
        if (!pw.w) continue;
        if (!capturing && r.bind >= 0 && pw.code != input::binding_code(r.bind)) {
            show_binding(pw, r.bind);
            continue;
        }
        if (r.slider) {
            float v;
            u32 bits = mem::r32(pw.w + 0x88);
            std::memcpy(&v, &bits, 4);
            if (r.key == "VOICE_VOLUME") {
                const int voices = int(std::lround(std::clamp(v, 0.0f, 1.0f) * 100.0f));
                if (voices != pw.shown) {
                    pw.shown = voices;
                    apply_row(r, voices);
                }
                continue;
            }
            int pct = kSensMin + int(std::lround(std::clamp(v, 0.0f, 1.0f) * float(kSensMax - kSensMin)));
            if (pct != pw.shown) {
                pw.shown = pct;
                apply_row(r, pct);
            }
            continue;
        }
        int idx = selected(pw.w);
        if (idx == pw.shown) continue;
        pw.shown = idx;
        if (r.bind < 0 && r.key != "PAD_RESET" && r.key != "RESET_BINDS") {
            apply_row(r, idx);
            if (r.key == "COMBINE_KINESIS" || r.key == "PAD_COMBINE_KINESIS") {
                g_panel_combine_kinesis = idx != 0;
                sync_combine_kinesis_widgets();
                refresh_tutorial_text();
            } else if (r.key == "RENDERER" && !render::enabled() && idx == 1) {  // not available
                select(pw.w, 0);
                pw.shown = 0;
            }
        } else if (r.bind >= 0) {
            if (idx == 1 && !capturing) {
                input::begin_capture(r.bind);
                g_was_capturing = true;
                LOGI("options: waiting for a key for %s", r.label.c_str());
            } else if (idx == 0 && capturing) {
                input::begin_capture(-1);  // arrow pressed again: cancel
            }
        } else if (idx == 1 && r.key == "PAD_RESET") {
            input::reset_pad_bindings();
            refresh_bindings();
            select(pw.w, 0);
            pw.shown = 0;
            LOGI("options: controller buttons reset to defaults");
        } else if (idx == 1) {  // reset controls
            input::reset_bindings();
            refresh_bindings();
            select(pw.w, 0);
            pw.shown = 0;
            LOGI("options: controls reset to defaults");
        }
    }
}

void undo_options() {
    for (size_t i = 0; i < port_rows().size() && i < g_port.size() && i < g_on_open.shown.size(); i++) {
        const PortRow& r = port_rows()[i];
        if (r.bind >= 0 || r.key == "PAD_RESET" || r.key == "RESET_BINDS") continue;
        const int now = r.key == "RENDERER" ? int(render::enabled()) : g_port[i].shown;  // (F8 switches it without the row)
        if (now == g_on_open.shown[i]) continue;
        apply_row(r, g_on_open.shown[i]);
        g_port[i].shown = g_on_open.shown[i];
    }
    if (g_shown_index != g_on_open.msaa_index && g_on_open.msaa_index >= 0) {
        hle::set_msaa(kAa[g_on_open.msaa_index].samples);
        g_shown_index = g_on_open.msaa_index;
    }
    // Last, the settings exactly as they were: also values the rows cannot show, and those that were not in the file.
    bool rebind = false;
    for (const auto& [key, value] : g_on_open.stored) {
        if (settings::get_string(key, "") == value) continue;
        if (value.empty()) settings::erase_key(key);
        else settings::set_string(key, value);
        rebind |= key.starts_with("bind_") || key.starts_with("padbind_");
    }
    if (rebind) input::reload_bindings();
    LOGI("options: changes undone");
}

// ---------------------------------------------------------------- options paging
// OptionsWindow scrolls a panel three pages wide; the game hard-codes the three pages in
// OptionsPanel::getWidth (3 x page width), OptionsWindow::canNext, the page label "{0}/3" in
// OptionsWindow::draw and the page snapping in OptionsWindow::onEvent. Those are patched for
// page_count() pages. The page arithmetic in canNext/canPrev/onEvent/draw assumes a three-page
// panel, so getWidth still reports three pages to them; everyone else (scroll limits) sees all.
struct Range {
    u32 lo, hi;
};
Range g_page_math[4];
bool window_open_soon();
bool window_open();
u32 fn_window_rect = 0, fn_scroll_event = 0, fn_play_sound = 0;

void on_panel_width(cpu::Ctx& c) {
    u32 pw = mem::r32(c.reg(0) + 0x70), lr = c.lr();
    int pages = page_count();
    for (auto& r : g_page_math)
        if (lr >= r.lo && lr < r.hi) pages = kGamePages;
    cpu::skip_function(c, pw * u32(pages));
}

// OptionsWindow::onEvent while not already snapping (+0xbc mode 0): the game's logic for any
// page count. A drag of more than 49 units past the current page snaps to the next/previous.
std::atomic<u32> g_loading_wait_ticks{0};  // LayerLoadingWait seen updating
u32 g_window = 0, g_window_vtable = 0, g_window_ticks = 0;  // options window seen recently (its events run every frame)
int g_cur_page = 1;                    // page the window is on
u32 g_label_str = 0;                   // the page label's format string (guest wide string, 48 chars)
Uint64 g_snap_perf_prev = 0;           // last UpdateEvent timestamp during a fast options page snap

bool valid_window(u32 win) {
    return win && mem::range_mapped(win, 0xc8) && (!g_window_vtable || mem::r32(win) == g_window_vtable);
}

// Side arrows of the pause menu's Options (left, right). LayerMainMenu shows and hides the title screen's
// pair itself, from canPrev/canNext; the game's Hud never does, so the port does it the same way.
u32 g_pause_arrows[2] = {}, g_pause_arrow_vtable = 0;
u32 fn_widget_visible = 0, fn_widget_enabled = 0;
constexpr u32 kWidgetEnabledOffset = 0x24;

void update_pause_arrows() {
    if (!fn_widget_visible || !fn_widget_enabled) return;
    for (int side : {0, 1}) {
        const u32 b = g_pause_arrows[side];
        if (!b || !mem::range_mapped(b, kWidgetEnabledOffset + 1) || mem::r32(b) != g_pause_arrow_vtable) continue;
        const u32 want = (side == 0 ? g_cur_page > 1 : g_cur_page < page_count()) ? 1 : 0;
        if ((mem::r8(b + kWidgetEnabledOffset) != 0) == (want != 0)) continue;
        cpu::call(fn_widget_visible, {b, want});
        cpu::call(fn_widget_enabled, {b, want});
    }
}

void set_page_label(int page);
void on_window_delete(cpu::Ctx& c) {
    if (c.reg(0) != g_window) return;
    g_pause_arrows[0] = g_pause_arrows[1] = 0;
    g_cur_page = 1;  // the next window opens on the first page: no stale title or arrows while it fades in
    set_page_label(1);
    g_window = g_window_vtable = g_window_ticks = 0;
    g_snap_perf_prev = 0;
}

void set_page_label(int page) {
    if (!g_label_str) return;
    std::string label = std::string(page_title(page)) + "  {0}/" + std::to_string(page_count());
    for (size_t i = 0; i <= label.size() && i < 47; i++) mem::w16(g_label_str + u32(2 * i), i < label.size() ? u16(label[i]) : 0);
}

// A category page is as tall as its rows, which makes the window scroll it vertically (ScrollingWindow
// handles both axes; the game's own pages are exactly one window tall). The panel's height (+0x74,
// what OptionsPanel::getHeight returns) is set for the page the window is on.
u32 g_height_panel = 0, g_height_orig = 0;
int g_height_page = 0;
void set_panel_height(u32 win, int page) {
    u32 panel = mem::r32(win + 0x7c);
    if (!panel) return;
    if (panel != g_height_panel) g_height_panel = panel, g_height_orig = mem::r32(panel + 0x74);
    mem::w32(panel + 0x74, page > kGamePages ? std::max(g_height_orig, u32(page_height(page))) : g_height_orig);
}

void on_window_event(cpu::Ctx& c) {
    u32 win = c.reg(0), ev = c.reg(1);
    if (!win || !mem::range_mapped(win, 0xc8)) return;
    g_window = win;
    g_window_vtable = mem::r32(win);
    g_window_ticks = SDL_GetTicks();
    if (mem::r32(win + 0xbc) != 0) {
        update_pause_arrows();
        if (mem::r32(ev + 4) == 10) {  // UpdateEvent: fast ease-out snap (~110-130 ms)
            const Uint64 now_perf = SDL_GetPerformanceCounter();
            const double freq = double(SDL_GetPerformanceFrequency());
            const float dt = (g_snap_perf_prev && freq > 0.0)
                                 ? float(double(now_perf - g_snap_perf_prev) / freq)
                                 : (1.0f / 60.0f);
            g_snap_perf_prev = now_perf;
            float cur = 0.0f;
            u32 bits = mem::r32(win + 0xc0);
            std::memcpy(&cur, &bits, 4);
            const int target = s32(mem::r32(win + 0xc4));
            const SnapStep step = advance_options_snap(cur, target, dt);
            std::memcpy(&bits, &step.pos, 4);
            const s32 iscroll = step.done ? target : s32(std::lround(step.pos));
            mem::w32(win + 0xc0, bits);
            mem::w32(win + 0x9c, u32(iscroll));
            mem::w32(win + 0x8c, 0);
            const u32 res = cpu::call(fn_scroll_event, {win, ev}) & 0xff;
            mem::w32(win + 0x9c, u32(iscroll));
            mem::w32(win + 0xc0, bits);
            if (step.done) {
                mem::w32(win + 0xbc, 0);
                mem::w32(win + 0xa0, 0);
                g_snap_perf_prev = 0;
            }
            cpu::skip_function(c, u32(s32(int8_t(res))));
            return;
        }
        cpu::skip_function(c, 0);
        return;
    }
    g_snap_perf_prev = 0;
    u32 panel = mem::r32(win + 0x7c);
    if (!panel || !mem::range_mapped(panel, 0x78)) return;
    static u32 rect = mem::heap_alloc(16);
    cpu::call(fn_window_rect, {rect, win});
    float w;
    u32 bits = mem::r32(rect + 8);
    std::memcpy(&w, &bits, 4);
    int pw = int(mem::r32(panel + 0x70));
    int half = int(-(float(kGamePages * pw) - w)) / 2;  // -(page width), as the game computes it
    if (half == 0) return;
    int scroll = s32(mem::r32(win + 0x9c));
    int p = int(std::ceil(float(scroll) / float(half) - 0.5f));
    int page = p + 1, pages = page_count();
    if (page != g_cur_page) {  // arrived on another page: start at its top
        g_cur_page = std::clamp(page, 1, pages);
        mem::w32(win + 0xa0, 0);
        set_page_label(g_cur_page);
    }
    update_pause_arrows();
    if (mem::r32(win + 0x7c) != g_height_panel || page != g_height_page) {
        g_height_page = page;
        set_panel_height(win, std::clamp(page, 1, pages));
    }
    u32 res = cpu::call(fn_scroll_event, {win, ev}) & 0xff;
    int moved = p * half - scroll;
    int mode = 0, target = 0;
    if (moved > 49 && page < pages) {
        mode = 1;
        target = (p + 1) * half;
    } else if (moved < -49 && page > 1) {
        mode = 2;
        target = (p - 1) * half;
    }
    if (mode) {
        float now = float(s32(mem::r32(win + 0x9c))), zero = 0;
        std::memcpy(&bits, &zero, 4);
        mem::w32(win + 0x8c, bits);
        mem::w32(win + 0xbc, u32(mode));
        std::memcpy(&bits, &now, 4);
        mem::w32(win + 0xc0, bits);
        mem::w32(win + 0xc4, u32(target));
        mem::w32(win + 0xa0, 0);
        g_snap_perf_prev = SDL_GetPerformanceCounter();
        const int next_page = std::clamp(page + (mode == 1 ? 1 : -1), 1, pages);
        g_cur_page = next_page;
        set_page_label(g_cur_page);
        g_height_page = g_cur_page;
        set_panel_height(win, g_cur_page);
        static u32 swipe = guest::wstring("deadspace/ui/swipe");
        cpu::call(fn_play_sound, {swipe});
    }
    cpu::skip_function(c, u32(s32(int8_t(res))));
}

// Starts (or retargets) the page-turn animation of `win` by `dir` pages, as a swipe would
// (OptionsWindow snap mode +0xbc 1 = next / 2 = previous, from scroll +0xc0 to target +0xc4).
bool turn_page(u32 win, int dir) {
    if (!valid_window(win)) return false;
    u32 panel = mem::r32(win + 0x7c);
    if (!panel || !mem::range_mapped(panel, 0x78)) return false;
    static u32 rect = mem::heap_alloc(16);
    cpu::call(fn_window_rect, {rect, win});
    float w;
    u32 bits = mem::r32(rect + 8);
    std::memcpy(&w, &bits, 4);
    int pw = int(mem::r32(panel + 0x70));
    int half = int(-(float(kGamePages * pw) - w)) / 2;  // -(page width), as the game computes it
    if (half == 0) return false;
    const bool turning = mem::r32(win + 0xbc) != 0;
    const int scroll = s32(mem::r32(win + 0x9c));
    const int active_target = s32(mem::r32(win + 0xc4));
    const PageTurn turn = compute_options_turn(scroll, active_target, turning, half, page_count(), dir);
    if (!turn.valid) return false;
    float now = float(scroll), zero = 0;
    std::memcpy(&bits, &zero, 4);
    mem::w32(win + 0x8c, bits);
    mem::w32(win + 0xbc, turn.mode);
    std::memcpy(&bits, &now, 4);
    mem::w32(win + 0xc0, bits);
    mem::w32(win + 0xc4, u32(turn.target_scroll));
    mem::w32(win + 0xa0, 0);
    g_snap_perf_prev = SDL_GetPerformanceCounter();
    g_cur_page = turn.target_page;
    set_page_label(g_cur_page);
    g_height_page = g_cur_page;
    set_panel_height(win, g_cur_page);
    play_page_sound();
    return true;
}

// LayerMainMenu / Hud ::onStringIdEvent: a click on a side arrow of the open options window. Retail iPad
// calls OptionsWindow::NextWindow / PrevWindow here; the Android game ignores these buttons.
void on_side_arrow_event(cpu::Ctx& c) {
    const u32 ev = c.reg(1);
    if (!ev || !mem::range_mapped(ev, 0x10) || !window_open()) return;
    std::string id;
    for (u32 p = mem::r32(ev + 8), e = mem::r32(ev + 12); p && p < e && id.size() < 32 && mem::range_mapped(p, 2); p += 2)
        id += char(mem::r16(p));
    const int dir = id == "BTN_ARROW_RIGHT" ? 1 : id == "BTN_ARROW_LEFT" ? -1 : 0;
    if (!dir) return;
    turn_page(g_window, dir);
    cpu::skip_function(c, 1);
}

bool window_open() {
    if (!g_window) return false;
    if (!valid_window(g_window)) {
        g_window = g_window_vtable = g_window_ticks = 0;
        return false;
    }
    return SDL_GetTicks() - g_window_ticks < 200;
}
bool window_open_soon() { return window_open(); }

// Patches one instruction after checking it is the expected one.
bool patch_insn(u32 off, u32 expect, u32 insn) {
    u32 a = mem::ELF_BASE + off;
    if (mem::r32(a) != expect) {
        LOGW("options paging: unexpected instruction at %08x (%08x)", a, mem::r32(a));
        return false;
    }
    mem::w32(a, insn);
    return true;
}

void install_paging() {
    u32 width = elf::find("_ZN12OptionsPanel8getWidthEv");
    u32 ev = elf::find("_ZN13OptionsWindow7onEventERKN2im5EventE");
    u32 next = elf::find("_ZN13OptionsWindow7canNextEv"), prev = elf::find("_ZN13OptionsWindow7canPrevEv");
    u32 draw = elf::find(
        "_ZN13OptionsWindow4drawERN2im14SpriteGraphicsERN5eastl10shared_ptrINS0_11TexturePackENS3_9allocatorENS3_"
        "17smart_ptr_deleterIS5_EEEEffff");
    fn_window_rect = elf::find("_ZN15ScrollingWindow13getWindowRectEv");
    fn_scroll_event = elf::find("_ZN15ScrollingWindow7onEventERKN2im5EventE");
    fn_play_sound = elf::find("_ZN2im12SoundManager9playSoundERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    // these offsets are for this exact library build
    if (!width || ev != mem::ELF_BASE + 0xe3880 || next != mem::ELF_BASE + 0xda4f4 || prev != mem::ELF_BASE + 0xda44c ||
        draw != mem::ELF_BASE + 0xe4560 || !fn_window_rect || !fn_scroll_event || !fn_play_sound) {
        LOGW("options paging: game functions not found; extra option pages disabled");
        return;
    }
    const u32 n = u32(page_count());
    // canNext: page <= 2  ->  page <= n-1
    // draw: clamp the shown page to 1..3  ->  1..n, and the label "{0}/3" -> "{0}/n"
    if (!patch_insn(0xda584, 0xE3500002, 0xE3500000 | (n - 1)) || !patch_insn(0xe4608, 0xE3530002, 0xE3530000 | n) ||
        !patch_insn(0xe460c, 0x13A03003, 0xC3A03000 | n))
        return;
    u32 str = g_label_str = mem::data_alloc(96, 4);
    set_page_label(1);
    // the string is addressed PC-relatively: literal = string - (add instruction + 8)
    for (auto [lit, add] : {std::pair{0xe4738u, 0xe463cu}, {0xe473cu, 0xe4678u}, {0xe4740u, 0xe4694u}})
        mem::w32(mem::ELF_BASE + lit, str - (mem::ELF_BASE + add + 8));
    g_page_math[0] = {next, next + 0xa8};
    g_page_math[1] = {prev, prev + 0xa8};
    g_page_math[2] = {ev, ev + 0x31c};
    g_page_math[3] = {draw, draw + 0x1e4};
    cpu::hook_entry(width, "OptionsPanel::getWidth", on_panel_width);
    cpu::hook_entry(ev, "OptionsWindow::onEvent", on_window_event);
    if (u32 wdel0 = elf::find("_ZN13OptionsWindowD0Ev"))
        cpu::hook_entry(wdel0, "OptionsWindow::~OptionsWindow (deleting)", on_window_delete);
    if (u32 wdel1 = elf::find("_ZN13OptionsWindowD1Ev"))
        cpu::hook_entry(wdel1, "OptionsWindow::~OptionsWindow (complete)", on_window_delete);
    fn_widget_visible = elf::find("_ZN12LayoutWidget10setVisibleEa");
    fn_widget_enabled = elf::find("_ZN12LayoutWidget10setEnabledEa");
    for (const char* sym : {"_ZN13LayerMainMenu15onStringIdEventERK13StringIdEvent", "_ZN3Hud15onStringIdEventERK13StringIdEvent"}) {
        const u32 fn = elf::find(sym);
        if (!fn || !cpu::hook_entry(fn, sym, on_side_arrow_event)) LOGW("options paging: side arrows unavailable via %s", sym);
    }
    LOGI("options: %u pages", n);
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

// ---------------------------------------------------------------- fading the added rows
// Opening and closing Options is animated by OptionsUIAnimator, which has the names of the game's own rows built in and
// shares its time out between them. The added rows would be there before and after all the others. They are not given to
// it, which would change the timing of the game's rows, but take their opacity from those each time the panel is drawn.
constexpr u32 kPanelContentOffset = 0x38u, kSubLayoutLayoutOffset = 0x6cu, kLayoutAlphaOffset = 0x24u;
constexpr const char* kFadeOrder[] = {"BTN_SFX", "BTN_MUSIC", "BTN_LANGUAGE", "BTN_BRIGHTNESS",  // (the pause menu has Brightness,
                                      "BTN_SUBTITLES", "BTN_TUTORIALS", "BTN_AUTO_RELOAD"};      // the main menu Language)
u32 fn_get_entity = 0, fn_entity_release = 0, fn_set_layout_alpha = 0;
u32 g_faded_panel = 0;                // the panel the layouts below belong to
std::vector<u32> g_game_row_layouts;  // in fade order
u32 g_aa_layout = 0;

u32 row_layout(u32 content, const std::string& name) {
    static const u32 found = mem::data_alloc(12, 4), text = mem::data_alloc(128, 4);
    if (name.size() >= 64) return 0;
    for (size_t i = 0; i <= name.size(); i++) mem::w16(text + u32(2 * i), i < name.size() ? u16(u8(name[i])) : u16(0));
    cpu::call(fn_get_entity, {found, content, text});
    const u32 entity = mem::r32(found);
    cpu::call(fn_entity_release, {found});  // (the layout keeps it)
    return entity ? mem::r32(entity + kSubLayoutLayoutOffset) : 0;
}

void find_row_layouts(u32 panel) {
    g_faded_panel = panel;
    g_game_row_layouts.clear();
    const u32 content = mem::r32(mem::r32(panel + kPanelContentOffset) + kSubLayoutLayoutOffset);
    for (const char* name : kFadeOrder)
        if (const u32 layout = row_layout(content, name)) g_game_row_layouts.push_back(layout);
    g_aa_layout = row_layout(content, "BTN_ANTI_ALIASING");
    for (size_t i = 0; i < g_port.size(); i++) g_port[i].layout = row_layout(content, "BTN_PORT_" + port_rows()[i].key);
}

void on_panel_draw(cpu::Ctx& c) {
    if (!g_panel || c.reg(0) != g_panel) return;
    if (g_faded_panel != g_panel) find_row_layouts(g_panel);
    std::vector<float> game_rows;
    for (const u32 layout : g_game_row_layouts) game_rows.push_back(*mem::ptr<float>(layout + kLayoutAlphaOffset));
    const auto fade = [&](u32 layout, float position) {
        if (!layout) return;
        const float alpha = added_row_fade(position, game_rows);
        if (*mem::ptr<float>(layout + kLayoutAlphaOffset) == alpha) return;
        u32 bits;
        std::memcpy(&bits, &alpha, 4);
        cpu::call(fn_set_layout_alpha, {layout, bits});
    };
    // On a page of added rows, the first one in view goes with the game's first row, and so on. Voices and Headphone 3D are
    // between two.
    const float scrolled = g_window && g_cur_page > kGamePages ? -float(s32(mem::r32(g_window + 0xa0))) / kRowPitch : 0.0f;
    fade(g_aa_layout, 0.0f - scrolled);
    for (size_t i = 0; i < g_port.size() && i < port_rows().size(); i++) {
        const PortRow& r = port_rows()[i];
        fade(g_port[i].layout, r.page == kPageGeneral ? 0.5f : float(r.row) - scrolled);
    }
}

void install_row_fade() {
    const u32 draw = elf::find("_ZN12OptionsPanel4drawERN2im14SpriteGraphicsERN5eastl10shared_ptrINS0_11TexturePackENS3_"
                               "9allocatorENS3_17smart_ptr_deleterIS5_EEEEffff");
    fn_get_entity = elf::find("_ZN2im6layout6Layout9getEntityEPKw");
    fn_entity_release = elf::find("_ZN5eastl10shared_ptrIN2im6layout6EntityENS_9allocatorENS_17smart_ptr_deleterIS3_EEED1Ev");
    fn_set_layout_alpha = elf::find("_ZN2im6layout6Layout14setAlphaFactorEf");
    if (!draw || !fn_get_entity || !fn_entity_release || !fn_set_layout_alpha ||
        !cpu::hook_entry(draw, "OptionsPanel::draw", on_panel_draw))
        LOGW("options: the added rows do not fade with the others");
}

void on_panel_delete(cpu::Ctx& c) {
    if (c.reg(0) != g_panel) return;
    g_panel = g_selector = 0;
    g_faded_panel = g_aa_layout = 0;
    g_game_row_layouts.clear();
    g_port.clear();
    input::begin_capture(-1);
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

void set_pause_options_arrow(int side, u32 button) {
    if (side < 0 || side > 1 || !button) return;
    g_pause_arrows[side] = button;
    g_pause_arrow_vtable = mem::r32(button);
}
void play_page_sound() {
    static u32 swipe = guest::wstring("deadspace/ui/swipe");
    if (fn_play_sound) cpu::call(fn_play_sound, {swipe});
}
std::string current_level() { return g_current_level; }
bool options_page(int dir) { return window_open() && turn_page(g_window, dir); }
bool options_open() { return window_open(); }
// `button` is the left arrow of an options row that waits for a key or resets (it has no value to change).
// Slider and Selector keep their arrow buttons at +0x58 (left) and +0x64 (right).
bool options_row_is_action(u32 button) {
    if (!window_open() || !button) return false;
    for (size_t i = 0; i < port_rows().size() && i < g_port.size(); i++) {
        const auto& r = port_rows()[i];
        if (r.bind < 0 && r.key != "RESET_BINDS" && r.key != "PAD_RESET") continue;
        if (g_port[i].w && mem::r32(g_port[i].w + 0x58) == button) return true;
    }
    return false;
}
bool options_turning() { return window_open() && mem::r32(g_window + 0xbc) != 0; }
bool loading_wait() { return g_loading_wait_ticks && SDL_GetTicks() - g_loading_wait_ticks < 200; }

// Mouse wheel over the options window: scrolls a category page.
bool options_wheel(int dy) {
    if (!window_open() || g_cur_page <= kGamePages || mem::r32(g_window + 0xbc) != 0) return false;
    static u32 rect = mem::heap_alloc(16);
    cpu::call(fn_window_rect, {rect, g_window});
    float wh;
    u32 bits = mem::r32(rect + 12);
    std::memcpy(&wh, &bits, 4);
    int lo = -std::max(0, int(page_height(g_cur_page) - wh));
    int old = s32(mem::r32(g_window + 0xa0)), y = std::clamp(old + dy * int(kRowPitch), lo, 0);
    mem::w32(g_window + 0xa0, u32(y));
    return y != old;  // false at either end
}

bool options_click(float x, float y) {
    if (!window_open()) return false;
    // the arrows beside "//Options" in the window header (decoration in the game's layout), in
    // layout units from the top centre of the screen
    float k = menu_nav::ui_scale(g_config.screen_h);
    float lx = (x - g_config.screen_w * 0.5f) / k, ly = y / k;
    if (ly < 15 || ly > 58) return false;
    if (lx > -205 && lx < -150) return turn_page(g_window, -1), true;
    if (lx > 145 && lx < 200) return turn_page(g_window, 1), true;
    return false;
}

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
    const Lang* lang = nullptr;
    for (auto& l : kLangs)
        if (p == std::string("published/stringdata/") + l.dir + "/deadspace.bin") lang = &l;
    if (!layouts && !sound_base_file && !lang) return nullptr;

    auto set_pad_text_state = [&](const std::shared_ptr<const std::vector<u8>>& res) {
        if (!lang) return;
        g_pad_text_active.store((std::string(lang->dir) == "en-us") && (res != nullptr), std::memory_order_relaxed);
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
            bool ok = layouts ? patch_layouts(db) : patch_strings(db, *lang);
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
    native_skinning::install();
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
    fn_add_toggle = elf::find("_ZN12OptionsPanel15addToggleWidgetEN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    fn_add_slider = elf::find("_ZN12OptionsPanel15addSliderWidgetEN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    fn_set_index = elf::find("_ZN8Selector16setSelectedIndexEi");
    fn_add_option = elf::find("_ZN8Selector9addOptionERKNS_6OptionE");
    fn_set_pct = elf::find("_ZN6Slider11setSlidePctEf");
    fn_alloc_ctor = elf::find("_ZN2im20StringEASTLAllocatorC1EPKc");
    fn_wstring_ctor = elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEC1EPKwRKS2_");
    u32 init = elf::find("_ZN12OptionsPanel4initEffff");
    u32 del = elf::find("_ZN12OptionsPanelD0Ev");
    u32 del1 = elf::find("_ZN12OptionsPanelD1Ev");
    if (u32 ll = elf::find("_ZN11Application9loadLevelERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEi"))
        cpu::hook_entry(ll, "Application::loadLevel", on_load_level);
    if (!fn_add_toggle || !fn_add_slider || !fn_set_index || !fn_add_option || !fn_set_pct || !fn_alloc_ctor ||
        !fn_wstring_ctor || !init || !del) {
        LOGW("options: game functions not found, port menu entries disabled");
        return;
    }
    cpu::hook_entry(init, "OptionsPanel::init", on_panel_init);
    cpu::hook_entry(del, "OptionsPanel::~OptionsPanel", on_panel_delete);
    if (u32 reset = elf::find("_ZN12OptionsPanel5resetEv")) cpu::hook_entry(reset, "OptionsPanel::reset", on_panel_reset);
    const u32 hud_event = elf::find("_ZN3Hud15onStringIdEventERK13StringIdEvent"),
              menu_event = elf::find("_ZN13LayerMainMenu15onStringIdEventERK13StringIdEvent"),
              get_sfx = elf::find("_ZNK8Settings12getSFXVolumeEv");
    if (hud_event && menu_event && get_sfx) {
        g_options_back_sites[0] = hud_event + 0x124;
        g_options_back_sites[1] = menu_event + 0x3e4;
        cpu::hook_entry(get_sfx, "Settings::getSFXVolume", on_get_sfx_volume);
    }
    if (del1) cpu::hook_entry(del1, "OptionsPanel::~OptionsPanel (complete)", on_panel_delete);
    install_paging();
    install_row_fade();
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

// Scroll bar at the right edge of the options window on a category page: where the view is in the page.
void draw_scrollbar() {
    if (!window_open() || g_cur_page <= kGamePages || mem::r32(g_window + 0xbc) != 0) return;
    static u32 rect = mem::heap_alloc(16);
    cpu::call(fn_window_rect, {rect, g_window});
    float r[4];
    std::memcpy(r, mem::host(rect), 16);  // x, y, w, h in layout units
    float content = page_height(g_cur_page);
    if (content <= r[3] + 1.0f) return;
    // window layouts sit in a 480-unit frame centred on the (wider) screen
    float k = menu_nav::ui_scale(g_config.screen_h), margin = (g_config.screen_w / k - 480.0f) * 0.5f;
    float scroll = std::clamp(-float(s32(mem::r32(g_window + 0xa0))), 0.0f, content - r[3]);
    float tx = (margin + 240.0f + 158.0f) * k,  // just inside the window frame's right edge
           ty = (r[1] + 2.0f) * k, tw = 3.5f * k, th = (r[3] - 4.0f) * k;
    float thumb = std::max(th * r[3] / content, 10.0f * k), ty2 = ty + (th - thumb) * scroll / (content - r[3]);
    hle::overlay_rect(tx, ty, tw, th, 0x0c2a3ec0u);        // track
    hle::overlay_rect(tx, ty2, tw, thumb, 0x8fdcffffu);    // thumb
}

void frame() {
    refresh_tutorial_text();
    draw_scrollbar();
    if (g_undo_pending) {
        g_undo_pending = false;
        undo_options();
    }
    if (!g_selector || g_options_backed_out) return;
    if (!g_panel || !mem::range_mapped(g_panel, 4) || mem::r32(g_panel) != g_panel_vtable) {  // panel went away without us noticing
        g_panel = g_selector = 0;
        g_port.clear();
        input::begin_capture(-1);
        return;
    }
    poll_port_rows();
    int idx = selected(g_selector);
    if (idx == g_shown_index) return;
    g_shown_index = idx;
    // option values hold the sample count
    u32 opts = mem::r32(g_selector + 0xa0), count = (mem::r32(g_selector + 0xa4) - opts) / 24;
    if (idx < 0 || u32(idx) >= count) return;
    int samples = int(mem::r32(opts + u32(idx) * 24));
    hle::set_msaa(samples);
    const int accepted = hle::msaa_samples();
    // Drivers may round sample counts or refuse the proposal. Persist and show
    // the live framebuffer's setting, never the rejected request.
    for (u32 i = 0; i < count; ++i) {
        if (int(mem::r32(opts + i * 24)) != accepted) continue;
        g_shown_index = int(i);
        if (idx != g_shown_index) select(g_selector, g_shown_index);
        break;
    }
    settings::set_int("msaa", accepted);
}

}  // namespace patches
