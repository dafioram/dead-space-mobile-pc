#include "companion.h"

#include <SDL.h>

#include <algorithm>
#include <utility>

#include "companion_pages.h"
#include "companion_state.h"
#include "input.h"
#include "log.h"
#include "settings.h"

namespace companion {
namespace {

constexpr Uint32 kDrawIntervalMs = 50, kReadIntervalMs = 100;
constexpr Uint32 kPlacementCheckMs = 500;  // displays unplugged, game moved to another one
constexpr Uint32 kSaveDelayMs = 700;       // after the last move or resize

SDL_Window* g_game = nullptr;
SDL_GLContext g_gl = nullptr;
std::string g_assets_dir;
bool g_font_loaded = false;
SDL_Window* g_win = nullptr;
SDL_Renderer* g_renderer = nullptr;
Choice g_choice;
bool g_run_only = false;  // g_choice came from the command line: do not save it
bool g_failed = false;    // no window or renderer: do not retry every check
Placement g_shown;        // what g_win currently is
Placement g_wanted;       // seen at the last check; applied when two checks agree
Uint32 g_next_draw = 0, g_next_check = 0, g_save_at = 0;
bool g_apply_now = false;
bool g_return_focus = false;  // after a click, once the button is up
Page g_page = Page::stats;
std::vector<Button> g_buttons;
MapOptions g_map;
Canvas g_canvas;
State g_state;
Uint32 g_next_read = 0;
// How long the game had to wait for the companion, for the log.
struct {
    int count = 0, worst_at = 0;
    double total_ms = 0, worst_ms = 0;
} g_cost;

void restore_gl_context() {
    if (SDL_GL_GetCurrentContext() != g_gl || SDL_GL_GetCurrentWindow() != g_game) SDL_GL_MakeCurrent(g_game, g_gl);
}

bool hidden(SDL_Window* w) { return (SDL_GetWindowFlags(w) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0; }

bool focused(SDL_Window* w) { return w && (SDL_GetWindowFlags(w) & SDL_WINDOW_INPUT_FOCUS) != 0; }

Rect rect_of(SDL_Window* w) {
    Rect r;
    SDL_GetWindowPosition(w, &r.x, &r.y);
    SDL_GetWindowSize(w, &r.w, &r.h);
    return r;
}

std::vector<Rect> display_bounds() {
    std::vector<Rect> out;
    for (int i = 0; i < SDL_GetNumVideoDisplays(); ++i) {
        SDL_Rect b{};
        SDL_GetDisplayBounds(i, &b);
        out.push_back({b.x, b.y, b.w, b.h});
    }
    return out;
}

// Direct3D 11 and Metal leave the game's GL context alone. SDL's OpenGL renderer works too (see
// restore_gl_context), but stalled at times on Windows with V-Sync on.
SDL_Renderer* create_renderer(SDL_Window* w) {
#if defined(_WIN32)
    const char* const order[] = {"direct3d11", "direct3d", "software"};
#elif defined(__APPLE__)
    const char* const order[] = {"metal", "software"};
#else
    const char* const order[] = {"opengl", "software"};
#endif
    for (const char* name : order) {
        for (int i = 0; i < SDL_GetNumRenderDrivers(); ++i) {
            SDL_RendererInfo info{};
            if (SDL_GetRenderDriverInfo(i, &info) != 0 || SDL_strcmp(info.name, name) != 0) continue;
            // No SDL_RENDERER_PRESENTVSYNC: the game must never wait for the companion's display.
            if (SDL_Renderer* r = SDL_CreateRenderer(w, i, 0)) return r;
            LOGW("companion: %s renderer unavailable: %s", name, SDL_GetError());
        }
    }
    return nullptr;
}

void close_window() {
    if (g_cost.count) {
        LOGI("companion: closed after %d updates, average %.2f ms, worst %.2f ms (update %d)", g_cost.count,
             g_cost.total_ms / g_cost.count, g_cost.worst_ms, g_cost.worst_at);
    }
    g_cost = {};
    g_canvas.detach();
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_win) SDL_DestroyWindow(g_win);
    g_renderer = nullptr;
    g_win = nullptr;
    g_shown = {};
    g_save_at = 0;
    g_return_focus = false;
    restore_gl_context();
}

void save_window_rect() {
    g_save_at = 0;
    if (g_win && g_shown.kind == Placement::Kind::window) {
        settings::set_string("companion_window", format_rect(rect_of(g_win)));
    }
}

void open_window(const Placement& placement) {
    const bool game_had_focus = focused(g_game);
    const auto displays = display_bounds();
    Rect r;
    Uint32 flags = SDL_WINDOW_ALLOW_HIGHDPI;
    if (placement.kind == Placement::Kind::full_display) {
        // A borderless window the size of the display: unlike real fullscreen, it neither minimises when the
        // game has focus nor gets a desktop of its own on macOS.
        r = displays[std::size_t(placement.display)];
        flags |= SDL_WINDOW_BORDERLESS;
    } else {
        r = window_rect(parse_rect(settings::get_string("companion_window", "")), displays,
                        SDL_GetWindowDisplayIndex(g_game));
        flags |= SDL_WINDOW_RESIZABLE;
    }
    SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "1");
    g_win = SDL_CreateWindow("Dead Space Companion", r.x, r.y, r.w, r.h, flags);
    SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "0");
    if (g_win) g_renderer = create_renderer(g_win);
    if (!g_renderer) {
        LOGW("companion: could not open the window: %s", SDL_GetError());
        close_window();
        g_failed = true;
        return;
    }
    g_canvas.attach(g_renderer);
    SDL_SetWindowMinimumSize(g_win, kMinWindowW, kMinWindowH);
    if (!g_font_loaded) g_canvas.load_font(g_assets_dir);
    g_font_loaded = true;
    g_shown = placement;
    g_next_draw = 0;
    restore_gl_context();
    if (game_had_focus && !focused(g_game)) SDL_RaiseWindow(g_game);
    SDL_RendererInfo info{};
    SDL_GetRendererInfo(g_renderer, &info);
    LOGI("companion: open mode=%s kind=%s display=%d rect=%s renderer=%s", format_choice(g_choice).c_str(),
         placement.kind == Placement::Kind::window ? "window" : "full display", SDL_GetWindowDisplayIndex(g_win) + 1,
         format_rect(rect_of(g_win)).c_str(), info.name);
}

void check_placement(Uint32 now) {
    if (!g_apply_now && !SDL_TICKS_PASSED(now, g_next_check)) return;
    g_next_check = now + kPlacementCheckMs;
    const Placement wanted = place(g_choice, SDL_GetNumVideoDisplays(), SDL_GetWindowDisplayIndex(g_game));
    const bool settled = g_apply_now || wanted == g_wanted;  // not halfway through dragging the game across
    g_wanted = wanted;
    g_apply_now = false;
    if (!settled || wanted == g_shown || g_failed) return;
    if (g_win) {
        if (g_save_at) save_window_rect();
        close_window();
    }
    if (wanted.kind != Placement::Kind::none) open_window(wanted);
}

// ---------------------------------------------------------------- drawing

// How much larger the system draws text on this display. On macOS, window sizes already take it into account.
float display_scale() {
#ifdef __APPLE__
    return 1.0f;
#else
    float dpi = 0;
    if (SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(g_win), nullptr, &dpi, nullptr) != 0) return 1.0f;
    return std::clamp(dpi / 96.0f, 1.0f, 4.0f);
#endif
}

bool small_layout() {
    const Rect r = rect_of(g_win);
    return use_small_layout(r.w, r.h, display_scale());
}

// While paused, there is no live player to read: what was shown stays.
void update_state() {
    State now = read_state();
    if (now.playing || !input::paused()) g_state = std::move(now);
}

void draw_content() { g_buttons = draw_page(g_canvas, g_state, g_page, g_map, small_layout()); }

// ---------------------------------------------------------------- events

Uint32 window_of(const SDL_Event& e) {
    switch (e.type) {
    case SDL_WINDOWEVENT: return e.window.windowID;
    case SDL_KEYDOWN:
    case SDL_KEYUP: return e.key.windowID;
    case SDL_TEXTINPUT: return e.text.windowID;
    case SDL_TEXTEDITING: return e.edit.windowID;
    case SDL_MOUSEMOTION: return e.motion.windowID;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: return e.button.windowID;
    case SDL_MOUSEWHEEL: return e.wheel.windowID;
    case SDL_FINGERDOWN:
    case SDL_FINGERUP:
    case SDL_FINGERMOTION: return e.tfinger.windowID;
    default: return 0;
    }
}

void zoom(int step) {
    if (!zoom_map(g_map, g_state, step, small_layout())) return;
    settings::set_int("companion_zoom", g_map.story_zoom);
    settings::set_int("companion_zoom_survival", g_map.survival_zoom);
}

void show_page(Page page) {
    if (page == g_page) return;
    g_page = page;
    settings::set_string("companion_page", page == Page::map ? "map" : "stats");
}

void perform(Action action) {
    switch (action) {
    case Action::show_map: show_page(Page::map); break;
    case Action::show_stats: show_page(Page::stats); break;
    case Action::zoom_in: zoom(1); break;
    case Action::zoom_out: zoom(-1); break;
    case Action::turn_map:
        if (g_state.map.room || g_map.zoom(g_state) == 0) return;  // these never turn
        g_map.turning = !g_map.turning;
        settings::set_int("companion_rotate", g_map.turning);
        break;
    case Action::show_enemies:
        g_map.story_enemies = !g_map.story_enemies;
        settings::set_int("companion_enemies", g_map.story_enemies);
        break;
    }
    g_next_draw = 0;
}

// A click or tap at a window position (not pixels: they differ on high-density displays).
void press(int x, int y) {
    g_return_focus = true;
    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_GetRendererOutputSize(g_renderer, &pw, &ph);
    if (ww <= 0 || wh <= 0) return;
    const float px = float(x) * float(pw) / float(ww), py = float(y) * float(ph) / float(wh);
    for (const Button& button : g_buttons) {
        if (button.box.contains(px, py)) return perform(button.action);
    }
}

// SDL drops the click that brings a window to the front, so look for a pressed button ourselves. Turning on
// SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH instead would also make such clicks fire in the game.
void press_that_gave_focus() {
    int x = 0, y = 0;
    if (!(SDL_GetGlobalMouseState(&x, &y) & SDL_BUTTON_LMASK)) return;
    const Rect r = rect_of(g_win);  // without the title bar, which is for dragging
    if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) press(x - r.x, y - r.y);
}

void window_event(const SDL_WindowEvent& e) {
    switch (e.event) {
    case SDL_WINDOWEVENT_CLOSE:
        LOGI("companion: closed by the player");
        if (g_save_at) save_window_rect();
        close_window();
        g_choice = {};
        g_wanted = {};
        if (!g_run_only) settings::set_string("companion", format_choice(g_choice));
        break;
    case SDL_WINDOWEVENT_FOCUS_GAINED: press_that_gave_focus(); break;
    case SDL_WINDOWEVENT_MOVED:
    case SDL_WINDOWEVENT_SIZE_CHANGED: g_save_at = SDL_GetTicks() + kSaveDelayMs; [[fallthrough]];
    case SDL_WINDOWEVENT_EXPOSED: g_next_draw = 0; break;
    default: break;
    }
}

}  // namespace

void init(SDL_Window* game, void* gl_context, const std::string& assets_dir, std::optional<Choice> run_only) {
    g_game = game;
    g_gl = gl_context;
    g_assets_dir = assets_dir;
    g_run_only = run_only.has_value();
    g_choice = run_only ? *run_only : parse_choice(settings::get_string("companion", "off")).value_or(Choice{});
    g_page = settings::get_string("companion_page", "stats") == "map" ? Page::map : Page::stats;
    g_map.turning = settings::get_int("companion_rotate", 0) != 0;
    g_map.story_enemies = settings::get_int("companion_enemies", 0) != 0;
    const auto zoom_setting = [](const char* key, int normal) {
        const int level = settings::get_int(key, normal);
        return level >= 0 && level < int(kZoomScales.size()) ? level : normal;
    };
    g_map.story_zoom = zoom_setting("companion_zoom", kDefaultStoryZoom);
    g_map.survival_zoom = zoom_setting("companion_zoom_survival", kDefaultSurvivalZoom);
    g_apply_now = true;
}

void shutdown() {
    if (!g_win) return;
    if (g_save_at) save_window_rect();
    close_window();
}

bool event(const SDL_Event& e) {
    if (e.type == SDL_RENDER_DEVICE_RESET) g_canvas.drop_textures();
    const Uint32 id = window_of(e);
    if (!g_game || event_is_for_game(id, SDL_GetWindowID(g_game))) return false;
    if (!g_win || id != SDL_GetWindowID(g_win)) return true;  // left over from a closed companion
    if (e.type == SDL_WINDOWEVENT) window_event(e.window);
    else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) press(e.button.x, e.button.y);
    else if (e.type == SDL_MOUSEWHEEL && g_page == Page::map && e.wheel.y) perform(e.wheel.y > 0 ? Action::zoom_in : Action::zoom_out);
    return true;
}

void frame() {
    if (!g_game) return;
    const Uint32 now = SDL_GetTicks();
    check_placement(now);
    if (!g_win) return;
    if (g_save_at && SDL_TICKS_PASSED(now, g_save_at)) save_window_rect();
    if (g_return_focus && SDL_GetGlobalMouseState(nullptr, nullptr) == 0) {
        g_return_focus = false;
        if (focused(g_win) && can_give_focus_back(rect_of(g_win), rect_of(g_game))) SDL_RaiseWindow(g_game);
    }
    if (g_next_draw && !SDL_TICKS_PASSED(now, g_next_draw)) return;
    g_next_draw = now + kDrawIntervalMs;
    if (hidden(g_win)) return;
    const Uint64 began = SDL_GetPerformanceCounter();
    if (!g_next_read || SDL_TICKS_PASSED(now, g_next_read)) {
        g_next_read = now + kReadIntervalMs;
        update_state();
    }
    draw_content();
    SDL_RenderPresent(g_renderer);
    restore_gl_context();
    const double ms = double(SDL_GetPerformanceCounter() - began) * 1000.0 / double(SDL_GetPerformanceFrequency());
    ++g_cost.count;
    g_cost.total_ms += ms;
    if (ms > g_cost.worst_ms) g_cost.worst_ms = ms, g_cost.worst_at = g_cost.count;
}

Choice choice() { return g_choice; }

void set_choice(const Choice& choice) {
    g_choice = choice;
    g_run_only = false;
    g_failed = false;
    g_apply_now = true;
    settings::set_string("companion", format_choice(choice));
}

bool has_focus() { return focused(g_win); }

bool switch_page() {
    if (!g_win || !in_view(rect_of(g_win), rect_of(g_game), hidden(g_win), focused(g_win))) return false;
    perform(g_page == Page::map ? Action::show_stats : Action::show_map);
    return true;
}

bool read_pixels(std::vector<unsigned char>& rgb, int& w, int& h) {
    if (!g_win) return false;
    update_state();
    draw_content();
    SDL_GetRendererOutputSize(g_renderer, &w, &h);
    rgb.resize(std::size_t(w) * std::size_t(h) * 3);
    const bool ok = SDL_RenderReadPixels(g_renderer, nullptr, SDL_PIXELFORMAT_RGB24, rgb.data(), w * 3) == 0;
    restore_gl_context();
    return ok;
}

}  // namespace companion
