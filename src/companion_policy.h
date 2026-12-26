// Where the companion window goes and which events belong to it. No SDL here, so that tests can cover it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace companion {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Rect&) const = default;
};

inline Rect intersection(const Rect& a, const Rect& b) {
    const int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
}

// From the command line, or the dev command: off, auto, window or display1..display9.
struct Choice {
    enum class Mode { off, automatic, window, display };
    Mode mode = Mode::off;
    int display = 0;  // 1-based, for Mode::display
    bool operator==(const Choice&) const = default;
};
inline constexpr int kMaxDisplayChoice = 9;

inline std::optional<Choice> parse_choice(std::string_view text) {
    if (text == "off") return Choice{};
    if (text == "auto") return Choice{Choice::Mode::automatic};
    if (text == "window") return Choice{Choice::Mode::window};
    constexpr std::string_view prefix = "display";
    if (text.size() == prefix.size() + 1 && text.substr(0, prefix.size()) == prefix) {
        const int n = text.back() - '0';
        if (n >= 1 && n <= kMaxDisplayChoice) return Choice{Choice::Mode::display, n};
    }
    return std::nullopt;
}

inline std::string format_choice(const Choice& choice) {
    switch (choice.mode) {
    case Choice::Mode::automatic: return "auto";
    case Choice::Mode::window: return "window";
    case Choice::Mode::display: return "display" + std::to_string(choice.display);
    case Choice::Mode::off: break;
    }
    return "off";
}

struct Placement {
    enum class Kind { none, window, full_display };
    Kind kind = Kind::none;
    int display = 0;  // 0-based, for Kind::full_display
    bool operator==(const Placement&) const = default;
};

// Fills a whole display only if the game is not on it. Without a free display, or when the chosen one is
// unplugged, it is an ordinary window.
inline Placement place(const Choice& choice, int display_count, int game_display) {
    using Kind = Placement::Kind;
    switch (choice.mode) {
    case Choice::Mode::off: return {};
    case Choice::Mode::window: return {Kind::window};
    case Choice::Mode::display:
        if (choice.display >= 1 && choice.display <= display_count && choice.display - 1 != game_display) {
            return {Kind::full_display, choice.display - 1};
        }
        return {Kind::window};
    case Choice::Mode::automatic:
        for (int i = 0; i < display_count; ++i) {
            if (i != game_display) return {Kind::full_display, i};
        }
        return {Kind::window};
    }
    return {};
}

// Updates a second (the companion_fps setting).
inline constexpr int kSlowest = 10, kFastest = 60, kDefaultRate = 30;
// How long to wait after an update: a little less than its share of a second. It then lands on the same game frame each
// time; otherwise some would just miss it and come a frame later than others.
inline std::uint32_t wait_ms(int rate) { return std::uint32_t(1000 / std::clamp(rate, kSlowest, kFastest) - 3); }

inline constexpr int kMinWindowW = 480, kMinWindowH = 300;

// The remembered window position, if enough of its title bar is still on a display to drag it; otherwise a
// default size near the corner of the game's display.
inline Rect window_rect(const std::optional<Rect>& saved, const std::vector<Rect>& displays, int game_display) {
    constexpr int kTitleH = 30, kGrabW = 120;
    if (saved && saved->w >= kMinWindowW && saved->h >= kMinWindowH) {
        for (const Rect& display : displays) {
            const Rect seen = intersection({saved->x, saved->y, saved->w, kTitleH}, display);
            if (seen.w < kGrabW || seen.h < kTitleH) continue;
            return {saved->x, saved->y, std::min(saved->w, display.w), std::min(saved->h, display.h)};
        }
    }
    Rect display{0, 0, 1280, 720};
    if (game_display >= 0 && game_display < int(displays.size())) display = displays[std::size_t(game_display)];
    const int w = std::max(kMinWindowW, std::min(1120, display.w * 6 / 10));
    return {display.x + display.w / 20, display.y + display.h / 20 + kTitleH, w, std::max(kMinWindowH, w * 10 / 16)};
}

inline std::optional<Rect> parse_rect(const std::string& text) {
    Rect r;
    char end = 0;
    if (std::sscanf(text.c_str(), "%d,%d,%d,%d%c", &r.x, &r.y, &r.w, &r.h, &end) != 4) return std::nullopt;
    return r;
}

inline std::string format_rect(const Rect& r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.w) + "," + std::to_string(r.h);
}

// The game handles events of its own window and those without one (0: controllers, quit, dev commands). Anything
// else came from the companion, or from one that has just been closed.
inline bool event_is_for_game(std::uint32_t event_window, std::uint32_t game_window) {
    return event_window == 0 || event_window == game_window;
}

// Giving focus back raises the game's window, which would hide a companion lying on top of it.
inline bool can_give_focus_back(const Rect& companion, const Rect& game) {
    return intersection(companion, game) == Rect{};
}

// Whether the player can see the companion. The game's window is on top of it unless the companion has focus.
inline bool in_view(const Rect& companion, const Rect& game, bool minimized, bool companion_focused) {
    return !minimized && (companion_focused || intersection(companion, game) != companion);
}

}  // namespace companion
