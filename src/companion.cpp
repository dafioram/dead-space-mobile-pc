#include "companion.h"

#include <SDL.h>

#include <cmath>

#include "hle/gles.h"
#include "log.h"
#include "settings.h"

namespace companion {
namespace {

constexpr Uint32 kDrawIntervalMs = 50;
constexpr Uint32 kPlacementCheckMs = 500;  // displays unplugged, game moved to another one
constexpr Uint32 kSaveDelayMs = 700;       // after the last move or resize

struct Color {
    Uint8 r, g, b;
};
constexpr Color kBackground{4, 11, 16}, kLine{44, 102, 127}, kBright{169, 228, 251}, kDim{95, 147, 168},
    kTabIdle{11, 28, 38}, kTabText{4, 20, 28};

SDL_Window* g_game = nullptr;
SDL_GLContext g_gl = nullptr;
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
int g_page = 0;               // 0 = Map, 1 = Stats
SDL_FRect g_tabs[2];          // in render pixels

void restore_gl_context() {
    if (SDL_GL_GetCurrentContext() != g_gl || SDL_GL_GetCurrentWindow() != g_game) SDL_GL_MakeCurrent(g_game, g_gl);
}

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
    SDL_SetWindowMinimumSize(g_win, kMinWindowW, kMinWindowH);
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

void set_color(const Color& c) { SDL_SetRenderDrawColor(g_renderer, c.r, c.g, c.b, 255); }

void line(float x0, float y0, float x1, float y1, float width, const Color& c) {
    set_color(c);
    const int n = std::max(1, int(width));
    const bool flat = std::fabs(x1 - x0) >= std::fabs(y1 - y0);
    for (int i = 0; i < n; ++i) {
        const float o = float(i) - float(n - 1) * 0.5f;
        SDL_RenderDrawLineF(g_renderer, x0 + (flat ? 0 : o), y0 + (flat ? o : 0), x1 + (flat ? 0 : o), y1 + (flat ? o : 0));
    }
}

float text_width(const std::string& s, float px) { return s.empty() ? 0.0f : (float(s.size()) * 6 - 1) * px; }

void text(float x, float y, float px, const std::string& s, const Color& c) {
    set_color(c);
    std::vector<SDL_FRect> dots;
    for (char ch : s) {
        for (int col = 0; col < 5; ++col) {
            const unsigned bits = hle::overlay_font_column(ch, col);
            for (int row = 0; row < 8; ++row) {
                if (bits & (1u << row)) dots.push_back({x + float(col) * px, y + float(row) * px, px, px});
            }
        }
        x += 6 * px;
    }
    if (!dots.empty()) SDL_RenderFillRectsF(g_renderer, dots.data(), int(dots.size()));
}

void frame_lines(float w, float h, float u) {
    const float m = 14 * u, c = 20 * u;
    const float xs[] = {m + c, w - m - c, w - m, w - m, w - m - c, m + c, m, m, m + c};
    const float ys[] = {m, m, m + c, h - m - c, h - m, h - m, h - m - c, m + c, m};
    for (int i = 0; i < 8; ++i) line(xs[i], ys[i], xs[i + 1], ys[i + 1], std::max(1.0f, 1.2f * u), kLine);
    const float t = std::max(2.0f, 2.4f * u), len = 34 * u;
    line(m, m + c + len, m, m + c, t, kBright);
    line(m, m + c, m + c, m, t, kBright);
    line(m + c, m, m + c + len, m, t, kBright);
    line(w - m, h - m - c - len, w - m, h - m - c, t, kBright);
    line(w - m, h - m - c, w - m - c, h - m, t, kBright);
    line(w - m - c, h - m, w - m - c - len, h - m, t, kBright);
}

void draw_content() {
    int iw = 0, ih = 0;
    SDL_GetRendererOutputSize(g_renderer, &iw, &ih);
    const float w = float(iw), h = float(ih), u = std::min(w / 960.0f, h / 600.0f);
    set_color(kBackground);
    SDL_RenderClear(g_renderer);
    frame_lines(w, h, u);
    const char* const names[] = {"MAP", "STATS"};
    const float px = std::max(1.0f, std::floor(2.4f * u));
    for (int i = 0; i < 2; ++i) {
        SDL_FRect& tab = g_tabs[i];
        tab = {36 * u + float(i) * 116 * u, 28 * u, 106 * u, 42 * u};
        set_color(i == g_page ? kBright : kTabIdle);
        SDL_RenderFillRectF(g_renderer, &tab);
        text(tab.x + (tab.w - text_width(names[i], px)) * 0.5f, tab.y + (tab.h - 7 * px) * 0.5f, px, names[i],
             i == g_page ? kTabText : kDim);
    }
    const std::string note = "NOTHING TO SHOW YET";
    text((w - text_width(note, px)) * 0.5f, h * 0.5f, px, note, kDim);
}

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

// A click or tap at a window position (not pixels: they differ on high-density displays).
void press(int x, int y) {
    g_return_focus = true;
    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_GetRendererOutputSize(g_renderer, &pw, &ph);
    if (ww <= 0 || wh <= 0) return;
    const float px = float(x) * float(pw) / float(ww), py = float(y) * float(ph) / float(wh);
    for (int i = 0; i < 2; ++i) {
        const SDL_FRect& tab = g_tabs[i];
        if (px >= tab.x && px < tab.x + tab.w && py >= tab.y && py < tab.y + tab.h && g_page != i) {
            g_page = i;
            g_next_draw = 0;
        }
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

void init(SDL_Window* game, void* gl_context, std::optional<Choice> run_only) {
    g_game = game;
    g_gl = gl_context;
    g_run_only = run_only.has_value();
    g_choice = run_only ? *run_only : parse_choice(settings::get_string("companion", "off")).value_or(Choice{});
    g_apply_now = true;
}

void shutdown() {
    if (!g_win) return;
    if (g_save_at) save_window_rect();
    close_window();
}

bool event(const SDL_Event& e) {
    const Uint32 id = window_of(e);
    if (!g_game || event_is_for_game(id, SDL_GetWindowID(g_game))) return false;
    if (!g_win || id != SDL_GetWindowID(g_win)) return true;  // left over from a closed companion
    if (e.type == SDL_WINDOWEVENT) window_event(e.window);
    else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) press(e.button.x, e.button.y);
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
    if (SDL_GetWindowFlags(g_win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) return;
    draw_content();
    SDL_RenderPresent(g_renderer);
    restore_gl_context();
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

bool read_pixels(std::vector<unsigned char>& rgb, int& w, int& h) {
    if (!g_win) return false;
    draw_content();
    SDL_GetRendererOutputSize(g_renderer, &w, &h);
    rgb.resize(std::size_t(w) * std::size_t(h) * 3);
    const bool ok = SDL_RenderReadPixels(g_renderer, nullptr, SDL_PIXELFORMAT_RGB24, rgb.data(), w * 3) == 0;
    restore_gl_context();
    return ok;
}

}  // namespace companion
