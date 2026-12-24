#include "companion_font.h"
#include "companion_policy.h"
#include "companion_state.h"

#include <cmath>
#include <cstring>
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

void test_state_text_and_levels() {
    require(level_of(225, 225) == Level::good && level_of(113, 225) == Level::good, "above half is good");
    require(level_of(112.5f, 225) == Level::low && level_of(57, 225) == Level::low, "half and below is low");
    require(level_of(56.25f, 225) == Level::critical && level_of(0, 0) == Level::critical, "a quarter and below is critical");
    require(with_thousands(0) == "0" && with_thousands(999) == "999" && with_thousands(1000) == "1,000" &&
                with_thousands(564589) == "564,589" && with_thousands(-1234567) == "-1,234,567", "thousands separators");
    require(clock_text(0) == "0:00" && clock_text(59999) == "0:59" && clock_text(198000) == "3:18" &&
                clock_text(3600000) == "60:00", "clocks count whole seconds");
    require(!use_small_layout(1120, 700, 1.0f) && !use_small_layout(1920, 1080, 1.5f), "a monitor gets the full page");
    require(use_small_layout(960, 640, 1.0f) && use_small_layout(1920, 1080, 2.5f), "a small or very dense screen does not");
}

// A font with three characters: A is a square, B the same square moved by a composite glyph, C an octagon-like
// shape made only of curve control points.
std::vector<std::uint8_t> synthetic_font() {
    std::vector<std::uint8_t> glyf, loca, out;
    const auto p16 = [](std::vector<std::uint8_t>& v, int x) { v.push_back(std::uint8_t(x >> 8)), v.push_back(std::uint8_t(x)); };
    const auto p32 = [&](std::vector<std::uint8_t>& v, unsigned x) { p16(v, int(x >> 16)), p16(v, int(x & 0xffff)); };
    const auto simple = [&](std::uint8_t flag, std::vector<int> xs, std::vector<int> ys) {
        for (int v : {1, 0, 0, 0, 0, int(xs.size()) - 1, 0}) p16(glyf, v);
        for (std::size_t i = 0; i < xs.size(); ++i) glyf.push_back(flag);
        for (auto* values : {&xs, &ys}) for (int v : *values) p16(glyf, v);
        if (glyf.size() & 1) glyf.push_back(0);
    };
    const auto mark = [&] { p16(loca, int(glyf.size() / 2)); };
    mark();  // glyph 0 is empty
    mark();
    simple(1, {100, 0, 400, 0}, {0, 400, 0, -400});  // glyph 1: x 100-500, y 0-400
    mark();
    for (int v : {-1, 0, 0, 0, 0, 0x0003, 1, 200, 100}) p16(glyf, v);  // glyph 2: glyph 1 moved by (200, 100)
    mark();
    simple(0, {0, 0, 400, 0}, {0, 400, 0, -400});  // glyph 3: four control points, no point on the curve
    mark();
    std::vector<std::uint8_t> head(54), maxp, hhea(36), hmtx, cmap;
    head[18] = 1000 >> 8, head[19] = 1000 & 255;
    p32(maxp, 0x10000), p16(maxp, 4);
    hhea[35] = 2;
    for (int v : {0, 0, 600, 0, 0, 0}) p16(hmtx, v);  // the last width also counts for glyphs 2 and 3
    for (int v : {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x43, 0xffff, 0, 0x41, 0xffff, 1 - 0x41, 1, 0, 0}) p16(cmap, v);
    const std::pair<const char*, std::vector<std::uint8_t>*> tables[] = {{"cmap", &cmap}, {"glyf", &glyf}, {"head", &head},
        {"hhea", &hhea}, {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}};
    p32(out, 0x10000), p16(out, 7), p32(out, 0), p16(out, 0);
    std::size_t at = 12 + 16 * 7;
    for (const auto& [tag, data] : tables) {
        out.insert(out.end(), tag, tag + 4);
        p32(out, 0), p32(out, unsigned(at)), p32(out, unsigned(data->size()));
        at += data->size();
    }
    for (const auto& entry : tables) out.insert(out.end(), entry.second->begin(), entry.second->end());
    return out;
}

double coverage(const GlyphBitmap& b) {
    double sum = 0;
    for (std::uint8_t a : b.alpha) sum += a / 255.0;
    return sum;
}

void test_font() {
    Font font;
    require(!font.loaded() && !font.has(U'A') && font.advance(U'A', 100) == 0 && font.render(U'A', 100).w == 0, "no font, no text");
    require(font.load(synthetic_font()), "the synthetic font loads");
    require(font.has(U'A') && font.has(U'C') && !font.has(U'D') && !font.has(U'\u65e5'), "character lookup");
    require(font.advance(U'A', 100) == 60.0f && font.advance(U'C', 100) == 60.0f, "widths scale with the size");
    const GlyphBitmap a = font.render(U'A', 100);
    require(a.w == 40 && a.h == 40 && a.left == 10 && a.top == 40, "a square on whole pixels");
    require(std::fabs(coverage(a) - 1600) < 0.01, "a filled square covers all its pixels");
    const GlyphBitmap b = font.render(U'B', 100);
    require(b.w == 40 && b.left == 30 && b.top == 50 && std::fabs(coverage(b) - 1600) < 0.01, "composite glyphs are moved");
    const double thin = coverage(font.render(U'A', 101.3f)), want = 40.52 * 40.52;
    require(std::fabs(thin - want) < want * 0.01, "partly covered pixels add up to the exact area");
    // Midpoints of a 40 px square joined by quadratic curves: 5/6 of the square, a little less when flattened.
    const double curve = coverage(font.render(U'C', 100));
    require(curve > 1310 && curve < 1334, "contours without on-curve points");
    require(font.render(U'D', 100).w == 0, "unknown characters draw nothing");
}

void test_damaged_fonts() {
    const std::vector<std::uint8_t> good = synthetic_font();
    for (std::size_t n = 0; n < good.size(); n += 3) {
        Font font;
        font.load({good.begin(), good.begin() + std::ptrdiff_t(n)});
        for (char32_t c : U"ABC") font.render(c, 60);
    }
    for (std::size_t i = 0; i < good.size(); ++i) {
        for (std::uint8_t v : {std::uint8_t(0), std::uint8_t(0x7f), std::uint8_t(0xff)}) {
            std::vector<std::uint8_t> bad = good;
            bad[i] = v;
            Font font;
            font.load(std::move(bad));
            for (char32_t c : U"ABC") font.render(c, 60), font.advance(c, 60);
        }
    }
}

}  // namespace

int main() {
    try {
        test_choice_round_trip();
        test_placement();
        test_window_rect();
        test_rect_text();
        test_events_and_focus();
        test_state_text_and_levels();
        test_font();
        test_damaged_fonts();
        std::cout << "companion tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "companion tests failed: " << e.what() << "\n";
        return 1;
    }
}
