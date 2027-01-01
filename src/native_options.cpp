#include "native_options.h"

#include "hle/hle.h"
#include "input.h"
#include "log.h"
#include "options_screen.h"

namespace native_options {
namespace {

options::Screen g_screen;
bool g_open = false, g_fonts = false;

using options::Kind;
using options::Row;

// A trial of the drawing: every kind of row, and every alphabet the game has.
void sample_rows() {
    const auto row = [](const char* id, const char* label, Kind kind, int value, std::vector<std::string> choices = {}) {
        Row r;
        r.id = id, r.label = label, r.kind = kind, r.value = value, r.choices = std::move(choices);
        return r;
    };
    auto& tabs = g_screen.model.tabs;
    tabs.assign(5, {});
    const char* names[] = {"General", "Audio", "Graphics", "Controls", "Controller"};
    for (int i = 0; i < 5; i++) tabs[std::size_t(i)].label = names[i];
    tabs[0].rows = {row("a", "Anti-Aliasing", Kind::choice, 1, {"Off", "2x", "4x"}), row("b", "Brightness", Kind::slider, 40),
                    row("c", "Kantenglättung / Anticrénelage", Kind::choice, 0, {"Désactivé", "Größe"}),
                    row("d", "明るさ アンチエイリアス", Kind::choice, 0, {"いいえ", "はい"}), row("e", "抗锯齿 亮度", Kind::choice, 0, {"否", "是"}),
                    row("f", "안티 앨리어싱", Kind::choice, 0, {"아니요", "예"}), row("g", "Greyed out", Kind::slider, 70)};
    tabs[0].rows[6].enabled = false;
    tabs[0].rows[6].note = "Why it is greyed out";
    for (int t = 1; t < 5; t++)
        for (int i = 0; i < 6 * t; i++) tabs[std::size_t(t)].rows.push_back(i % 7 ? row("k", "Key", Kind::binding, i) : row("", "Heading", Kind::heading, 0));
}

void on_effect(const options::Effect& e) {
    if (e.kind == options::Effect::keep || e.kind == options::Effect::discard || e.kind == options::Effect::close) g_open = false;
}

}  // namespace

bool open() {
    if (g_open) return true;
    if (!std::exchange(g_fonts, true)) g_screen.painter.load_fonts(hle::g_assets_dir);
    if (!g_screen.painter.has_text()) return false;
    sample_rows();
    g_screen.on_effect = on_effect;
    g_screen.open();
    input::release_all();
    return g_open = true;
}

bool is_open() { return g_open; }

bool event(const SDL_Event& e, SDL_Window* window, const ToGame& to_game) {
    if (!g_open) return false;
    switch (e.type) {
    case SDL_CONTROLLERDEVICEADDED: case SDL_CONTROLLERDEVICEREMOVED: case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERAXISMOTION:
    case SDL_KEYUP:
        input::event(e, window);  // (it keeps track of what is held, and sends the D-pad and the stick back as keys)
        return true;
    case SDL_KEYDOWN:
        // Screenshots and full screen work everywhere.
        if (e.key.keysym.sym == SDLK_F11 || e.key.keysym.sym == SDLK_F12 || (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT)))
            return false;
        break;
    case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: break;
    default: return false;
    }
    float x = -1, y = -1;
    int mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    if (e.type == SDL_MOUSEMOTION) mx = e.motion.x, my = e.motion.y;
    if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) mx = e.button.x, my = e.button.y;
    to_game(mx, my, x, y);
    input::note_device(e, window);
    g_screen.event(e, x, y);
    return true;
}

void pad_button(int button) {
    using options::Command;
    if (button == SDL_CONTROLLER_BUTTON_B || button == SDL_CONTROLLER_BUTTON_START) g_screen.press(Command::back);
    else if (button == SDL_CONTROLLER_BUTTON_X) g_screen.press(Command::apply);
}

void tap(float x, float y) { g_screen.tap(x, y); }

void draw(int width, int height) {
    if (!g_open) return;
    g_screen.pad = input::using_pad();
    g_screen.draw(width, height);
}

}  // namespace native_options
