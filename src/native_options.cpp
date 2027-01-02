#include "native_options.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

#include "companion.h"
#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "hle/gles.h"
#include "hle/hle.h"
#include "host_file.h"
#include "input.h"
#include "log.h"
#include "memory.h"
#include "msaa_setting.h"
#include "native_audio.h"
#include "options_screen.h"
#include "render/native.h"
#include "sbin.h"
#include "settings.h"
#include "survival_mode.h"

namespace native_options {
namespace {

using options::Effect;
using options::Kind;
using options::Row;

// ---------------------------------------------------------------- the game's own settings
// Every Settings setter writes settings.sb. They are only called when the player keeps the changes; until then a change is
// shown with the functions that the setters use themselves. Two functions must stay unused: Settings::resetSettings and
// resetSettingsNotBrightness also select the first save slot.
struct Game {
    u32 instance, language, language_count, language_at, set_language, free_text, sfx, set_sfx, music, set_music, brightness, set_brightness,
        subtitles, set_subtitles, tutorials, set_tutorials, reload, set_reload, sensitivity, set_sensitivity, inverted, set_inverted,
        sounds, category_volume, play_sound, world_brightness, application, on_language, title_state;
} fn{};

bool find_functions() {
    const std::pair<u32*, const char*> all[] = {
        {&fn.instance, "_ZN8Settings11getInstanceEv"},
        {&fn.language, "_ZNK8Settings11getLanguageEv"},
        {&fn.language_count, "_ZN8Settings16getLanguageCountEv"},
        {&fn.language_at, "_ZN8Settings20getSupportedLanguageEi"},
        {&fn.set_language, "_ZN8Settings18setLanguageByIndexEi"},
        {&fn.free_text, "_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEED1Ev"},
        {&fn.sfx, "_ZNK8Settings12getSFXVolumeEv"},
        {&fn.set_sfx, "_ZN8Settings12setSFXVolumeEf"},
        {&fn.music, "_ZNK8Settings14getMusicVolumeEv"},
        {&fn.set_music, "_ZN8Settings14setMusicVolumeEf"},
        {&fn.brightness, "_ZNK8Settings13getBrightnessEv"},
        {&fn.set_brightness, "_ZN8Settings13setBrightnessEf"},
        {&fn.subtitles, "_ZNK8Settings19areSubtitlesEnabledEv"},
        {&fn.set_subtitles, "_ZN8Settings19setSubtitlesEnabledEa"},
        {&fn.tutorials, "_ZNK8Settings19areTutorialsEnabledEv"},
        {&fn.set_tutorials, "_ZN8Settings19setTutorialsEnabledEa"},
        {&fn.reload, "_ZNK8Settings19isAutoReloadEnabledEv"},
        {&fn.set_reload, "_ZN8Settings20setAutoReloadEnabledEa"},
        {&fn.sensitivity, "_ZNK8Settings14getSensitivityEv"},
        {&fn.set_sensitivity, "_ZN8Settings14setSensitivityEf"},
        {&fn.inverted, "_ZNK8Settings10isYFlippedEv"},
        {&fn.set_inverted, "_ZN8Settings11setYFlippedEa"},
        {&fn.sounds, "_ZN2im12SoundManager15getSoundManagerEv"},
        {&fn.category_volume, "_ZN2im12SoundManager17setCategoryVolumeEPKcf"},
        {&fn.play_sound, "_ZN2im12SoundManager9playSoundERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE"},
        {&fn.world_brightness, "_ZN9GameWorld13setBrightnessEf"},
        {&fn.application, "_ZN11Application11getInstanceEv"},
        {&fn.on_language, "_ZN11Application16onLanguageChangeEv"},
        {&fn.title_state, "_ZN13LayerMainMenu15stateTransitionENS_5StateE"},
    };
    for (const auto& [to, name] : all) {
        *to = elf::find(name);
        if (!*to) {
            LOGW("options: %s not found", name);
            return false;
        }
    }
    return true;
}

u32 bits_of(float f) {
    u32 b;
    std::memcpy(&b, &f, 4);
    return b;
}
u32 game_settings() { return cpu::call(fn.instance); }
float get_float(u32 getter) {
    const u32 bits = cpu::call(getter, {game_settings()});
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
bool get_bool(u32 getter) { return (cpu::call(getter, {game_settings()}) & 0xff) != 0; }
void set_game(u32 setter, u32 value) { cpu::call(setter, {game_settings(), value}); }

void category_volume(const char* name, float volume) {
    static std::map<std::string, u32> names;
    u32& text = names[name];
    if (!text) text = mem::data_strdup(name);
    if (const u32 sounds = cpu::call(fn.sounds)) cpu::call(fn.category_volume, {sounds, text, bits_of(volume)});
}

void play(const char* sound) {
    static std::map<std::string, u32> names;
    u32& name = names[sound];
    if (!name) name = guest::wstring(std::string("deadspace/ui/") + sound);
    cpu::call(fn.play_sound, {name});
}

std::string read_wstring(u32 object) {
    std::string out;
    if (!object || !mem::range_mapped(object, 8)) return out;
    for (u32 p = mem::r32(object), end = mem::r32(object + 4); p && p < end && out.size() < 64 && mem::range_mapped(p, 2); p += 2)
        out += char(mem::r16(p));
    return out;
}

// ---------------------------------------------------------------- languages
// Settings::Language: the name's text id, the language and the folder of its texts, as strings of 20 bytes.
constexpr u32 kLanguageCode = 20, kLanguageFolder = 40;

int language_index() {
    static const u32 text = mem::data_alloc(32, 8);
    std::memset(mem::host(text), 0, 32);
    cpu::call(fn.language, {text, game_settings()});
    const std::string now = read_wstring(text);
    cpu::call(fn.free_text, {text});
    const int count = int(cpu::call(fn.language_count, {game_settings()}));
    for (int i = 0; i < count; i++) {
        const u32 language = cpu::call(fn.language_at, {game_settings(), u32(i)});
        if (now == read_wstring(language + kLanguageFolder) || now == read_wstring(language + kLanguageCode)) return i;
    }
    return 0;
}

// The game's own texts for what it has words for, in its current language.
std::map<std::string, std::string> g_words;
std::string g_words_folder;
void load_words() {
    const std::string folder = read_wstring(cpu::call(fn.language_at, {game_settings(), u32(language_index())}) + kLanguageFolder);
    if (folder == g_words_folder) return;
    g_words_folder = folder;
    g_words.clear();
    std::vector<std::uint8_t> file;
    if (std::FILE* f = host_file::open(hle::g_assets_dir + "/published/stringdata/" + folder + "/deadspace.bin", "rb")) {
        std::uint8_t buffer[65536];
        for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) file.insert(file.end(), buffer, buffer + n);
        std::fclose(f);
    }
    sbin::Database db;
    if (!db.parse(file)) return;
    const int s_table = db.find_struct("StringTable"), s_pair = db.find_struct("StringPair");
    if (s_table < 0 || s_pair < 0) return;
    const auto at = [](const std::uint8_t* p, int offset, auto value) { return std::memcpy(&value, p + offset, sizeof value), value; };
    const int pairs = db.field_offset(s_table, "stringpairs"), id = db.field_offset(s_pair, "stringid"), text = db.field_offset(s_pair, "string");
    for (std::size_t i = 0; i < db.object_count(); i++) {
        if (db.kind(i) != 0 || db.struct_of(i) != s_table) continue;
        const std::size_t list = std::size_t(at(db.body(i), pairs, s32()));
        for (u32 k = 0; k < db.array_count(list); k++) {
            const std::uint8_t* pair = db.body(list) + std::size_t(k) * db.array_stride(list);
            g_words[db.string(at(pair, id, u16()))] = db.string(at(pair, text, u16()));
        }
        return;
    }
}
std::string word(const char* id, const char* english) {
    const auto it = g_words.find(id);
    return it == g_words.end() || it->second.empty() ? english : it->second;
}

// Two words that the game has no text for, but that the port has in every language.
struct Language {
    const char *folder, *anti_aliasing, *off;
};
constexpr Language kLanguages[] = {
    {"en-us", "Anti-Aliasing", "Off"},          {"de-de", "Kantenglättung", "Aus"},
    {"fr-fr", "Anticrénelage", "Désactivé"},     {"it-it", "Anti-aliasing", "Disattivato"},
    {"es-es", "Antialiasing", "Desactivado"},    {"ru-ru", "Сглаживание", "Выкл."},
    {"ja-jp", "アンチエイリアス", "オフ"},        {"ko-kr", "안티 앨리어싱", "끄기"},
    {"zh-cn", "抗锯齿", "关"},
};
const Language& language_words() {
    for (const Language& l : kLanguages)
        if (g_words_folder == l.folder) return l;
    return kLanguages[0];
}

// ---------------------------------------------------------------- the rows
struct Item {
    Row row;
    std::function<void(int)> show;       // puts a value into effect without writing anything
    std::function<void()> undo;          // instead of show(original), where that would lose precision
    std::function<void(int)> keep;       // the game's settings: writes the value
    std::vector<std::string> keys = {};  // the port's settings: what show() changes in memory
};

options::Screen g_screen;
std::vector<Item> g_items;
bool g_available = false, g_open = false, g_in_level = false;
bool g_wanted = false;      // Options was chosen: opens after this frame
u32 g_title_layer = 0;
bool g_bindings_touched = false;
bool g_companion_open = false;  // when the rows were last greyed out
input::PadFamily g_pad_family = input::PadFamily::xbox;

// What the rows do, for the line at the bottom. In English only, as the names of the port's own rows are.
struct About {
    const char *id, *text;
};
constexpr About kAbout[] = {
    {"language", "The language of the game's texts. Changes when you apply."},
    {"brightness", "Makes the game darker or brighter."},
    {"subtitles", "Displays Voice Dialogue"},
    {"tutorials", "Shows hints about the controls and your equipment while you play."},
    {"auto_reload", "Refills a partly used clip when you stand still without aiming. An empty one always reloads when you shoot."},
    {"show_fps", "Shows how many frames are drawn per second."},
    {"survival_show_stats", "Shows wave, kills, score and Credits in one line during Survival, and announces each wave."},
    {"companion_rotate", "Turns the map so that the way you face is up. The view of the whole level never turns."},
    {"companion_enemies", "Shows enemies on the map in Story. Survival always shows them."},
    {"sfx_volume", "Volume of weapons, monsters, machines and menus."},
    {"voice_volume", "Volume of dialogue and suit announcements."},
    {"music_volume", "Volume of the music."},
    {"headphone_3d", "Lets you hear whether a sound is ahead of you or behind you. For headphones; leave it off with speakers."},
    {"renderer", "Native adds lights, shadows and effects. Legacy looks like the original; try it on a slower PC."},
    {"msaa", "Smooths jagged edges. Higher is smoother, but more work for the graphics card."},
    {"vsync", "Prevents tearing. Keeps the frame rate at or below the refresh rate of your screen."},
    {"fps_limit", "The highest frame rate allowed. A lower limit is less work for your PC."},
    {"texture_packs", "Uses sharper or custom textures, if you have installed any. Requires restart."},
    {"anisotropy", "Keeps floors and walls sharp when you see them at an angle."},
    {"bloom", "A soft glow around lights, screens and the glowing parts of the suit."},
    {"sharpen", "Makes details crisper. Menus and text stay as they are."},
    {"ambient_occlusion", "Soft shading in corners and gaps."},
    {"dynamic_lights", "Shots, explosions, lamps and the suit light up what is around them."},
    {"specular", "Lets surfaces shine where light falls on them."},
    {"shadows", "Shadows of characters, doors and other things that move."},
    {"light_shadows", "Lamps cast their own shadows, at some cost in speed."},
    {"light_contrast", "Darkens rooms, so that lights stand out."},
    {"vignette", "Darkens the edges of the picture."},
    {"sensitivity", "How fast the view turns, with the mouse and with a controller."},
    {"invert_y", "Moving the mouse or the stick up looks down."},
    {"mouse_sensitivity", "How fast the mouse turns the view. Works on top of Look Sensitivity."},
    {"mouse_smoothing", "Evens out jittery mouse movement, but the view follows a little later."},
    {"free_look", "While you stand still, the camera moves around Vandal, who keeps facing the same way."},
    {"combine_kinesis", "Interact also grabs things with Kinesis when there is nothing to use nearby."},
    {"melee_sound", "Plays the original swipe sound when you hit or stomp."},
    {"melee_arrow", "Shows the original swipe arrow when you hit or stomp."},
    {"pad_sensitivity", "How fast the stick turns the view. Works on top of Look Sensitivity."},
    {"pad_combine_kinesis", "Interact also grabs things with Kinesis when there is nothing to use nearby."},
};
std::string about(const Row& r) {
    // (%: the button that confirms, see Screen::hint)
    if (r.kind == Kind::binding)
        return r.id.rfind("button:", 0) == 0 ? "Press %, then the new button." : "Press %, then the new key or mouse button. If it is already in use, the two are swapped.";
    for (const About& a : kAbout)
        if (r.id == a.id) return a.text;
    return "";
}

Item* item(const std::string& id) {
    for (Item& i : g_items)
        if (i.row.id == id) return &i;
    return nullptr;
}
Row* row(const std::string& id) { return g_screen.model.find(id); }

Item choice(const char* id, std::string label, std::vector<std::string> choices, int value, int standard, std::function<void(int)> show) {
    Item i;
    i.row.id = id;
    i.row.label = std::move(label);
    i.row.kind = Kind::choice;
    i.row.choices = std::move(choices);
    i.row.value = value;
    i.row.standard = standard;
    i.show = std::move(show);
    return i;
}
Item slider(const char* id, std::string label, int min, int max, int value, int standard, std::function<void(int)> show) {
    Item i = choice(id, std::move(label), {}, std::clamp(value, min, max), standard, std::move(show));
    i.row.kind = Kind::slider;
    i.row.min = min;
    i.row.max = max;
    return i;
}
Item heading(const char* label) {
    Item i;
    i.row.kind = Kind::heading;
    i.row.label = label;
    return i;
}
Item unless(Item i, bool greyed, std::string why) {
    i.row.enabled = !greyed;
    if (greyed) i.row.note = std::move(why);
    return i;
}
Item kept_by(Item i, std::function<void(int)> keep, std::function<void()> undo = {}) {
    i.keep = std::move(keep);
    i.undo = std::move(undo);
    return i;
}

// A setting of the port that is only a number in port_settings.ini, read wherever it is used.
Item number(const char* key, std::string label, std::vector<std::string> choices, int standard) {
    const std::string name = key;
    const int value = std::clamp(settings::get_int(name, standard), 0, int(choices.size()) - 1);
    Item i = choice(key, std::move(label), std::move(choices), value, standard, [name](int v) { settings::set_int(name, v); });
    i.keys = {name};
    return i;
}
// One of the Native renderer's effects.
Item effect(const char* key, const char* label, std::vector<std::string> choices, int value, int standard, std::function<int(int)> set) {
    const std::string name = key;
    Item i = choice(key, label, std::move(choices), value, standard, [name, set](int v) { settings::set_int(name, set(v)); });
    i.keys = {name};
    return i;
}

// Rows that do nothing for now are greyed out.
bool is_one_of(const std::string& id, std::initializer_list<const char*> names) {
    return std::any_of(names.begin(), names.end(), [&](const char* name) { return id == name; });
}
void update_greyed() {
    g_companion_open = companion::is_open();
    for (const char* id : {"companion_rotate", "companion_enemies"})
        if (Row* r = row(id)) {
            r->enabled = g_companion_open;
            r->note = g_companion_open ? "" : "Only with the companion window (--companion).";
        }
    const Row* lights = row("dynamic_lights");
    for (options::Tab& t : g_screen.model.tabs)
        for (Row& r : t.rows) {
            const bool needs_lights = is_one_of(r.id, {"specular", "light_shadows", "light_contrast"});
            if (!needs_lights && !is_one_of(r.id, {"anisotropy", "bloom", "sharpen", "ambient_occlusion", "dynamic_lights", "shadows", "vignette"})) continue;
            r.note = !render::enabled() ? "Only with the Native renderer." : needs_lights && lights && !lights->value ? "Needs Dynamic Lights." : "";
            r.enabled = r.note.empty();
        }
}

constexpr int kSamples[] = {0, 2, 4, 8};
int samples_index(int samples) {
    int best = 0;
    for (int i = 0; i < int(std::size(kSamples)); i++)
        if (kSamples[i] <= samples) best = i;
    return best;
}

std::string binding_key(int i) { return (i >= input::kPadBindBase ? "padbind_" : "bind_") + std::string(input::binding(i).key); }
int binding_of(const Row& r) { return r.kind == Kind::binding ? std::atoi(r.id.c_str() + r.id.find(':') + 1) : -1; }

void show_bindings() {
    for (options::Tab& t : g_screen.model.tabs)
        for (Row& r : t.rows) {
            const int i = binding_of(r);
            if (i < 0) continue;
            r.value = r.standard = input::binding_code(i);
            // Another controller has other standard buttons: that is no change of the player's.
            const std::string key = binding_key(i);
            if (settings::get_string(key, "") == settings::held_value(key).value_or("")) r.original = r.value;
        }
}

void name_pad_buttons() {
    const auto name = [](int button) { return input::display_code_name(input::kPadCode + button, g_pad_family); };
    options::Texts& t = g_screen.texts;
    t.pad_a = name(SDL_CONTROLLER_BUTTON_A);
    t.pad_b = name(SDL_CONTROLLER_BUTTON_B);
    t.pad_x = name(SDL_CONTROLLER_BUTTON_X);
    t.pad_lb = name(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    t.pad_rb = name(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    t.pad_start = input::action_label("pause", true);
}

void build_rows() {
    load_words();
    options::Texts& t = g_screen.texts;
    t.title = word("BTN_OPTIONS", "Options");
    t.back = word("BTN_BACK", "Back");
    t.reset = word("RESET", "Reset");
    t.cancel = word("BTN_NEGATIVE", "Cancel");
    const std::vector<std::string> no_yes = {word("NO", "No"), word("YES", "Yes")}, levels = {language_words().off, "Low", "Medium", "High"};
    std::vector<Item> general, audio, graphics, controls, controller;

    // ---- General
    {
        std::vector<std::string> languages;
        const int count = int(cpu::call(fn.language_count, {game_settings()}));
        for (int i = 0; i < count; i++) {
            const std::string id = read_wstring(cpu::call(fn.language_at, {game_settings(), u32(i)}));
            languages.push_back(word(id.c_str(), id.c_str()));
        }
        // In a level the game would go on drawing letters that changing the language has thrown away.
        const int now = language_index();
        general.push_back(unless(kept_by(choice("language", word("LANGUAGE", "Language"), languages, now, now, {}), [](int v) {
            set_game(fn.set_language, u32(v));
            cpu::call(fn.on_language, {cpu::call(fn.application)});
            constexpr u32 kTitleMenu = 7;  // LayerMainMenu::State: entering it again gives it its texts in the new language
            if (g_title_layer) cpu::call(fn.title_state, {g_title_layer, kTitleMenu});
        }), g_in_level, "Can only be changed on the title screen."));
    }
    {
        const float before = get_float(fn.brightness);
        const auto show = [](float v) { if (const u32 world = input::world()) cpu::call(fn.world_brightness, {world, bits_of(v)}); };
        general.push_back(unless(kept_by(slider("brightness", word("BRIGHTNESS", "Brightness"), 0, 100, int(std::lround(before * 100)), 50,
                                                   [show](int v) { show(float(v) / 100.0f); }),
                                            [](int v) { set_game(fn.set_brightness, bits_of(float(v) / 100.0f)); }, [show, before] { show(before); }),
                                    !g_in_level, "Can only be changed while playing."));
    }
    general.push_back(kept_by(choice("subtitles", word("SUBTITLES", "Subtitles"), no_yes, get_bool(fn.subtitles), 1, {}),
                              [](int v) { set_game(fn.set_subtitles, u32(v)); }));
    general.push_back(kept_by(choice("tutorials", word("TUTORIALS", "Tutorials"), no_yes, get_bool(fn.tutorials), 1, {}),
                              [](int v) { set_game(fn.set_tutorials, u32(v)); }));
    general.push_back(kept_by(choice("auto_reload", word("AUTO_RELOAD", "Auto Reload"), no_yes, get_bool(fn.reload), 0, {}),
                              [](int v) { set_game(fn.set_reload, u32(v)); }));
    general.push_back(number("show_fps", "Show FPS", no_yes, 0));
    general.push_back(unless(number("survival_show_stats", "Survival Stats", no_yes, 0), !survival::available(), "Survival needs the files of the iPad version."));
    general.push_back(heading("Companion window"));
    Item turning = number("companion_rotate", "Turn Map With You", no_yes, 0);
    turning.show = [set = turning.show](int v) { set(v), companion::turn_map(v != 0); };
    general.push_back(std::move(turning));
    Item enemies = number("companion_enemies", "Show Enemies in Story", no_yes, 0);
    enemies.show = [set = enemies.show](int v) { set(v), companion::show_story_enemies(v != 0); };
    general.push_back(std::move(enemies));

    // ---- Audio
    {
        const float sfx = get_float(fn.sfx), music = get_float(fn.music);
        const auto show_sfx = [](float v) { category_volume("sfx", v), category_volume("ui", v); };
        audio.push_back(kept_by(slider("sfx_volume", word("SOUND_FX", "Sound FX"), 0, 100, int(std::lround(sfx * 100)), 75, [show_sfx](int v) {
            // Voices follow Sound FX until they have a value of their own. Here they have a row, so they stay where it says.
            if (settings::get_int("voice_volume", -1) < 0) native_audio::set_voice_volume(row("voice_volume")->value);
            show_sfx(float(v) / 100.0f);
        }), [](int v) { set_game(fn.set_sfx, bits_of(float(v) / 100.0f)); }, [show_sfx, sfx] { show_sfx(sfx); }));
        Item voices = slider("voice_volume", "Voices", 0, 100, native_audio::voice_volume(), 75, [](int v) { native_audio::set_voice_volume(v); });
        voices.keys = {"voice_volume"};
        audio.push_back(std::move(voices));
        audio.push_back(kept_by(slider("music_volume", word("MUSIC", "Music"), 0, 100, int(std::lround(music * 100)), 50,
                                       [](int v) { category_volume("music", float(v) / 100.0f); }),
                                [](int v) { set_game(fn.set_music, bits_of(float(v) / 100.0f)); }, [music] { category_volume("music", music); }));
        Item headphones = choice("headphone_3d", "Headphone 3D", no_yes, native_audio::headphone_3d(), 0, [](int v) { native_audio::set_headphone_3d(v != 0); });
        headphones.keys = {"headphone_3d"};
        audio.push_back(std::move(headphones));
    }

    // ---- Graphics
    {
        Item renderer = choice("renderer", "Renderer", {"Legacy", "Native"}, render::enabled(), hle::core_profile() ? 1 : 0, [](int v) {
            render::set_enabled(v != 0);
            settings::set_string("renderer", render::enabled() ? "native" : "legacy");
            update_greyed();
        });
        renderer.keys = {"renderer"};
        graphics.push_back(unless(std::move(renderer), !render::available(), "The Native renderer does not work with this graphics driver."));
        std::vector<std::string> samples;
        for (int n : kSamples)
            if (n <= hle::max_msaa()) samples.push_back(n ? std::to_string(n) + "x" : language_words().off);
        Item msaa = choice("msaa", language_words().anti_aliasing, samples, samples_index(hle::msaa_samples()), samples_index(msaa_setting::kDefault), [](int v) {
            hle::set_msaa(kSamples[v]);
            settings::set_int("msaa", hle::msaa_samples());
            if (Row* r = row("msaa")) r->value = samples_index(hle::msaa_samples());  // (the driver may refuse)
        });
        msaa.undo = [samples = hle::msaa_samples()] { hle::set_msaa(samples); };
        msaa.keys = {"msaa"};
        graphics.push_back(std::move(msaa));
        Item vsync = number("vsync", "V-Sync", no_yes, 1);
        vsync.show = [](int v) { settings::set_int("vsync", v), SDL_GL_SetSwapInterval(v); };
        graphics.push_back(std::move(vsync));

        std::vector<int> limits = {30, 60, 72, 90, 120, 144, 240, 0};
        const int limit = settings::get_int("fps_limit", 60);
        auto at = std::find(limits.begin(), limits.end(), limit);
        if (at == limits.end()) at = limits.insert(at, limit);  // written into the file by hand
        std::vector<std::string> names;
        for (int l : limits) names.push_back(l ? std::to_string(l) : "Unlimited");
        Item fps = choice("fps_limit", "Frame Rate Limit", names, int(at - limits.begin()), 1, [limits](int v) { settings::set_int("fps_limit", limits[std::size_t(v)]); });
        fps.keys = {"fps_limit"};
        graphics.push_back(std::move(fps));
        graphics.push_back(number("texture_packs", "Texture Packs", no_yes, 1));

        graphics.push_back(heading("Native renderer"));
        std::vector<std::string> filters = {language_words().off};
        for (int level = 2; level <= std::min(16, render::max_anisotropy()); level *= 2) filters.push_back(std::to_string(level) + "x");
        int filter = 0;
        for (int level = render::anisotropy(); level > 1; level /= 2) filter++;
        const int last = int(filters.size()) - 1;
        graphics.push_back(effect("anisotropy", "Texture Filtering", filters, std::min(filter, last), last,
                                  [](int v) { return render::set_anisotropy(1 << v), render::anisotropy(); }));
        graphics.push_back(effect("bloom", "Bloom", levels, render::bloom(), 1, [](int v) { return render::set_bloom(v), render::bloom(); }));
        graphics.push_back(effect("sharpen", "Sharpening", levels, render::sharpen(), 1, [](int v) { return render::set_sharpen(v), render::sharpen(); }));
        graphics.push_back(effect("ambient_occlusion", "Ambient Occlusion", levels, render::ao(), 0, [](int v) { return render::set_ao(v), render::ao(); }));
        graphics.push_back(effect("shadows", "Shadows", levels, render::shadows(), 2, [](int v) { return render::set_shadows(v), render::shadows(); }));
        graphics.push_back(effect("vignette", "Vignette", no_yes, render::vignette(), 0, [](int v) { return render::set_vignette(v != 0), v; }));

        graphics.push_back(heading("Dynamic lighting"));
        Item lights = effect("dynamic_lights", "Dynamic Lights", levels, render::lights_level(), 2,
                             [](int v) { return render::set_lights(v), render::lights_level(); });
        lights.show = [set = lights.show](int v) { set(v), update_greyed(); };
        graphics.push_back(std::move(lights));
        graphics.push_back(effect("specular", "Specular Highlights", levels, render::specular(), 2,
                                  [](int v) { return render::set_specular(v), render::specular(); }));
        graphics.push_back(effect("light_shadows", "Light Shadows", no_yes, render::light_shadows(), 0,
                                  [](int v) { return render::set_light_shadows(v != 0), v; }));
        graphics.push_back(effect("light_contrast", "Light Contrast", levels, render::env_light(), 2,
                                  [](int v) { return render::set_env_light(v), render::env_light(); }));
    }

    // ---- Controls and Controller
    const auto percent = [](const char* key, const char* label) {
        const std::string name = key;
        Item i = slider(key, label, 10, 300, settings::get_int(name, 100), 100, [name](int v) { settings::set_int(name, v); });
        i.keys = {name};
        return i;
    };
    const auto combine = [&](const char* id, const char* other) {
        const std::string twin = other;
        Item i = choice(id, "Combine Kinesis/Interact", no_yes, input::combine_kinesis(), 0, [twin](int v) {
            input::set_combine_kinesis(v != 0);
            if (Row* r = row(twin)) r->value = v;  // one setting on two pages
        });
        i.keys = {"combine_kinesis"};
        return i;
    };
    const auto bindings = [](std::vector<Item>& to, const char* id, int from, int count) {
        to.push_back(heading(from ? "Buttons" : "Keys"));
        for (int k = from; k < from + count; k++) {
            Item i;
            i.row.id = id + std::to_string(k);
            i.row.label = input::binding(k).label;
            i.row.kind = Kind::binding;
            i.row.value = i.row.standard = input::binding_code(k);
            i.keys = {binding_key(k)};
            to.push_back(std::move(i));
        }
    };
    {
        const float before = get_float(fn.sensitivity);  // 0.5 to 3.5, as the game's own slider goes
        controls.push_back(kept_by(slider("sensitivity", word("OPTIONS_SENSITIVITY", "Look Sensitivity"), 50, 350, int(std::lround(before * 100)), 100, {}),
                                   [](int v) { set_game(fn.set_sensitivity, bits_of(float(v) / 100.0f)); }));
    }
    controls.push_back(kept_by(choice("invert_y", word("OPTIONS_AXIS", "Invert Y Axis"), no_yes, get_bool(fn.inverted), 0, {}),
                               [](int v) { set_game(fn.set_inverted, u32(v)); }));
    controls.push_back(percent("mouse_sensitivity", "Mouse Sensitivity"));
    controls.push_back(number("mouse_smoothing", "Mouse Smoothing", no_yes, 0));
    controls.push_back(number("free_look", "Free Look (Standing)", no_yes, 1));
    controls.push_back(combine("combine_kinesis", "pad_combine_kinesis"));
    controls.push_back(number("melee_sound", "Melee/Stomp Sound", no_yes, 0));
    controls.push_back(number("melee_arrow", "Melee/Stomp Arrow", no_yes, 0));
    bindings(controls, "key:", 0, input::binding_count());
    controller.push_back(percent("pad_sensitivity", "Stick Sensitivity"));
    controller.push_back(combine("pad_combine_kinesis", "combine_kinesis"));
    bindings(controller, "button:", input::kPadBindBase, input::pad_binding_count());

    g_items.clear();
    g_screen.model.tabs.clear();
    for (auto& [name, items] : {std::pair<const char*, std::vector<Item>*>{"General", &general}, {"Audio", &audio}, {"Graphics", &graphics},
                                {"Controls", &controls}, {"Controller", &controller}}) {
        options::Tab tab{name, {}};
        for (Item& i : *items) {
            i.row.about = about(i.row);
            tab.rows.push_back(i.row);
        }
        g_screen.model.tabs.push_back(std::move(tab));
        std::move(items->begin(), items->end(), std::back_inserter(g_items));
    }
    update_greyed();
}

// ---------------------------------------------------------------- changes
void show(const Row& r) {
    const Item* i = item(r.id);
    if (i && i->show) i->show(r.value);
}

void close(bool keep) {
    input::begin_capture(-1);
    g_screen.capturing = nullptr;
    bool bindings = false, language = false;
    // The game's settings first: their functions may look at the port's.
    for (const Item& i : g_items) {
        const Row* r = i.row.selectable() ? row(i.row.id) : nullptr;
        if (!r) continue;
        if (keep && r->changed()) {
            if (i.row.id == "language") language = true;  // (last: it replaces the texts)
            else if (i.keep) i.keep(r->value);
            continue;
        }
        if (!keep && r->changed() && r->kind != Kind::binding) {
            if (i.undo) i.undo();
            else if (i.show) i.show(r->original);
        }
        bindings |= r->kind == Kind::binding;
        const bool follows = keep && i.row.id == "voice_volume" && row("sfx_volume")->changed();  // (see Sound FX)
        // Exactly as it was, also if it was not in the file or has a value that no row can show.
        if (!follows)
            for (const std::string& key : i.keys) settings::restore_held(key);
    }
    settings::release();
    if (bindings && g_bindings_touched) input::reload_bindings();
    g_open = false;
    if (language) item("language")->keep(row("language")->value);
    LOGI("options: closed, %s", keep ? "changes kept" : "nothing changed");
}

void on_effect(const Effect& e) {
    switch (e.kind) {
    case Effect::moved: break;
    case Effect::changed:
        show(*e.row);
        // As the game does, to hear the new volume. Not for every step of a slider that is being dragged.
        if (e.row->id == "sfx_volume") {
            static Uint32 last = 0;
            if (SDL_GetTicks() - last > 150) last = SDL_GetTicks(), play("button_down");
        }
        break;
    case Effect::capture:
        input::begin_capture(binding_of(*e.row));
        g_screen.capturing = e.row;
        g_bindings_touched = true;
        break;
    case Effect::reset: {
        // Sorted first: showing one row can grey out others, or make them usable.
        std::vector<Row*> usable, greyed;
        for (Row& r : g_screen.model.current().rows)
            if (r.selectable() && r.kind != Kind::binding) (r.enabled ? usable : greyed).push_back(&r);
        for (const Row* r : usable) show(*r);
        for (Row* r : greyed)
            if (r->enabled) r->value = r->standard, show(*r);
        for (const Row& r : g_screen.model.current().rows) {
            if (r.kind != Kind::binding) continue;
            binding_of(r) >= input::kPadBindBase ? input::reset_pad_bindings() : input::reset_bindings();
            g_bindings_touched = true;
            break;
        }
        show_bindings();
        break;
    }
    case Effect::keep:
        play("confirm");
        close(true);
        break;
    case Effect::discard:
    case Effect::close:
        play("back");
        close(false);
        break;
    case Effect::none: break;
    }
}

bool open_now() {
    if (g_open) return true;
    if (!g_available || !g_screen.painter.has_text()) return false;
    settings::hold();
    build_rows();
    g_bindings_touched = false;
    g_pad_family = input::pad_family();
    name_pad_buttons();
    g_screen.on_effect = on_effect;
    g_screen.binding_name = [](const Row& r) {
        return r.value >= input::kPadCode ? input::display_code_name(r.value, input::pad_family()) : input::code_name(r.value);
    };
    g_screen.open();
    input::release_all();
    LOGI("options: opened over the %s", g_in_level ? "pause menu" : "title screen");
    return g_open = true;
}

// LayerMainMenu / Hud ::onStringIdEvent: a button of the menu was pressed. Options does not get through to the game, whose menu
// stays as it is under the screen.
void on_menu_button(cpu::Ctx& c, bool in_level) {
    const u32 event = c.reg(1);
    if (!g_available || !event || !mem::range_mapped(event, 0x10) || read_wstring(event + 8) != "BTN_OPTIONS") return;
    g_in_level = in_level;
    g_title_layer = in_level ? 0 : c.reg(0);
    g_wanted = true;
    cpu::skip_function(c, 1);
}

}  // namespace

void install() {
    const u32 title = elf::find("_ZN13LayerMainMenu15onStringIdEventERK13StringIdEvent"), level = elf::find("_ZN3Hud15onStringIdEventERK13StringIdEvent");
    g_screen.painter.load_fonts(hle::g_assets_dir);
    g_available = find_functions() && title && level && g_screen.painter.has_text() &&
                  cpu::hook_entry(title, "LayerMainMenu::onStringIdEvent (options)", [](cpu::Ctx& c) { on_menu_button(c, false); }) &&
                  cpu::hook_entry(level, "Hud::onStringIdEvent (options)", [](cpu::Ctx& c) { on_menu_button(c, true); });
    if (!g_available) LOGW("options: the port's own screen is not available; using the game's, which has none of the port's settings");
}

bool is_open() { return g_open; }

bool event(const SDL_Event& e, SDL_Window* window, const ToGame& to_game) {
    if (!g_open) return false;
    const bool waiting = g_screen.capturing != nullptr;
    const auto give_to_input = [&] {
        input::event(e, window);
        if (waiting && !input::capturing()) {  // bound, or cancelled
            g_screen.capturing = nullptr;
            show_bindings();
        }
        return true;
    };
    switch (e.type) {
    case SDL_CONTROLLERDEVICEADDED: case SDL_CONTROLLERDEVICEREMOVED: case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERAXISMOTION:
    case SDL_KEYUP:
        return give_to_input();  // (it keeps track of what is held, and sends the D-pad and the stick back as keys)
    case SDL_KEYDOWN:
        // Screenshots and full screen work everywhere.
        if (e.key.keysym.sym == SDLK_F11 || e.key.keysym.sym == SDLK_F12 || (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT)))
            return false;
        if (waiting && (input::waiting_for_key() || e.key.keysym.scancode == SDL_SCANCODE_ESCAPE)) return give_to_input();
        if (waiting) return true;  // a controller button is wanted
        if (e.key.keysym.sym == SDLK_F8) {  // switches the renderer, as always, but through its row
            Row* r = row("renderer");
            if (r && r->enabled && !e.key.repeat) r->value = !r->value, show(*r);
            return true;
        }
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (waiting && input::waiting_for_key()) return give_to_input();
        if (waiting) {
            input::begin_capture(-1);
            g_screen.capturing = nullptr;
            return true;
        }
        break;
    case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: break;
    default: return false;
    }
    if (waiting) return true;
    float x = -1, y = -1;
    int mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    if (e.type == SDL_MOUSEMOTION) mx = e.motion.x, my = e.motion.y;
    if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) mx = e.button.x, my = e.button.y;
    to_game(mx, my, x, y);
    input::note_device(e, window);
    const int tab = g_screen.model.tab();
    g_screen.event(e, x, y);
    if (g_open && g_screen.model.tab() != tab) play("select");  // (the game's own pages play "swipe", which is much louder)
    return true;
}

void pad_button(int button) {
    using options::Command;
    if (button == SDL_CONTROLLER_BUTTON_B || button == SDL_CONTROLLER_BUTTON_START) g_screen.press(Command::back);
    else if (button == SDL_CONTROLLER_BUTTON_X) g_screen.press(Command::apply);
}

void tap(float x, float y) { g_screen.tap(x, y); }

void draw(int width, int height) {
    if (std::exchange(g_wanted, false)) open_now();
    if (!g_open) return;
    if (g_in_level && !input::paused()) {  // the level went away underneath
        close(false);
        return;
    }
    if (input::pad_family() != g_pad_family) {
        g_pad_family = input::pad_family();
        name_pad_buttons();
        show_bindings();
    }
    if (companion::is_open() != g_companion_open) update_greyed();  // (closed in the meantime)
    g_screen.pad = input::using_pad();
    g_screen.texts.press_key = g_screen.capturing && !input::waiting_for_key() ? "Press a button..." : "Press a key...";
    g_screen.draw(width, height);
}

std::vector<Part> parts() {
    std::vector<Part> out;
    const options::Layout& l = g_screen.layout();
    const options::Model& m = g_screen.model;
    const auto add = [&](std::string name, const options::Rect& r, bool enabled, int value, bool focused) {
        out.push_back({"OPT_" + std::move(name), int(r.x), int(r.y), int(r.w), int(r.h), enabled, value, focused});
    };
    if (!g_open) return out;
    if (m.prompt() != options::Model::Prompt::none) {
        for (int i = 0; i < m.prompt_count(); i++) add("ANSWER_" + std::to_string(i), prompt_button(l, i, m.prompt_count()), true, 0, m.prompt_choice() == i);
        return out;
    }
    for (std::size_t i = 0; i < l.tabs.size(); i++) add("TAB_" + std::to_string(i), l.tabs[i], true, int(i) == m.tab(), m.focused_tab() == int(i));
    const char* names[] = {"BACK", "RESET", "APPLY"};
    for (int i = 0; i < options::kButtons; i++) add(names[i], l.buttons[std::size_t(i)], true, 0, m.focused_button() == i);
    for (int i = 0; i < int(m.current().rows.size()); i++) {
        const Row& r = m.current().rows[std::size_t(i)];
        if (r.selectable()) add(r.id, m.row_rect(l, i), r.enabled, r.value, m.focused_row() == i);
    }
    return out;
}

}  // namespace native_options
