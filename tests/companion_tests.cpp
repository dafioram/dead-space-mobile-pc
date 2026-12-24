#include "companion_policy.h"

#include <iostream>
#include <stdexcept>

using namespace companion;

namespace {

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

using Mode = Choice::Mode;
using Kind = Placement::Kind;

void test_choice_round_trip() {
    for (const Choice& c : {Choice{}, Choice{Mode::automatic}, Choice{Mode::window}, Choice{Mode::display, 1},
                            Choice{Mode::display, 9}}) {
        require(parse_choice(format_choice(c)) == c, "every choice survives the settings file");
    }
    for (const char* bad : {"", "on", "display", "display0", "display12", "displayx", "Auto"}) {
        require(!parse_choice(bad), "unknown values are refused");
    }
}

void test_placement() {
    require(place({}, 2, 0).kind == Kind::none, "off opens nothing");
    require(place({Mode::automatic}, 1, 0).kind == Kind::window, "one display: a window");
    require(place({Mode::automatic}, 2, 0) == Placement{Kind::full_display, 1}, "auto fills the other display");
    require(place({Mode::automatic}, 2, 1) == Placement{Kind::full_display, 0}, "whichever one the game is not on");
    require(place({Mode::window}, 3, 0).kind == Kind::window, "window stays a window");
    require(place({Mode::display, 3}, 3, 0) == Placement{Kind::full_display, 2}, "a chosen display");
    require(place({Mode::display, 1}, 2, 0).kind == Kind::window, "never covers the game's display");
    require(place({Mode::display, 2}, 1, 0).kind == Kind::window, "an unplugged display falls back to a window");
}

void test_window_rect() {
    const std::vector<Rect> two = {{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}};
    const std::vector<Rect> one = {{0, 0, 1920, 1080}};
    const Rect on_second{2000, 100, 800, 500};
    require(window_rect(on_second, two, 0) == on_second, "the remembered position is kept");
    const Rect moved = window_rect(on_second, one, 0);
    require(moved.x + moved.w <= 1920 && moved.x >= 0 && moved.y >= 0, "a position on an unplugged display is dropped");
    require(window_rect(Rect{100, -200, 800, 500}, one, 0).y >= 0, "a title bar above the screen is dropped");
    require(window_rect(Rect{-700, 50, 800, 500}, one, 0).x >= 0, "too little title bar left to grab");
    require(window_rect(Rect{-600, 50, 800, 500}, one, 0).x == -600, "enough title bar left to grab");
    require(window_rect(Rect{10, 40, 5000, 4000}, one, 0) == Rect{10, 40, 1920, 1080}, "never larger than the display");
    require(window_rect(Rect{10, 40, 50, 20}, one, 0).w >= kMinWindowW, "a tiny remembered size is dropped");
    const Rect fresh = window_rect(std::nullopt, two, 1);
    require(fresh.x >= 1920 && fresh.w >= kMinWindowW && fresh.h >= kMinWindowH, "the first time: on the game's display");
    require(window_rect(std::nullopt, {}, 0).w >= kMinWindowW, "works without display information");
}

void test_rect_text() {
    const Rect r{-12, 34, 800, 500};
    require(parse_rect(format_rect(r)) == r, "position survives the settings file");
    require(!parse_rect("") && !parse_rect("1,2,3") && !parse_rect("1,2,3,4,5") && !parse_rect("a,b,c,d"),
            "damaged positions are refused");
}

void test_events_and_focus() {
    require(event_is_for_game(1, 1) && event_is_for_game(0, 1), "the game keeps its own events and controllers");
    require(!event_is_for_game(2, 1), "companion events, even late ones of a closed window, never reach the game");
    const Rect game{0, 0, 1920, 1080};
    require(can_give_focus_back({1920, 0, 1920, 1080}, game), "side by side: the game may be raised");
    require(!can_give_focus_back({100, 100, 800, 500}, game), "overlapping: raising the game would hide the companion");
}

}  // namespace

int main() {
    try {
        test_choice_round_trip();
        test_placement();
        test_window_rect();
        test_rect_text();
        test_events_and_focus();
        std::cout << "companion tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "companion tests failed: " << e.what() << "\n";
        return 1;
    }
}
