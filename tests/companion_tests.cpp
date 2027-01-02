#include "companion_font.h"
#include "companion_map.h"
#include "companion_policy.h"
#include "companion_state.h"

#include <algorithm>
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

void test_in_view() {
    const Rect game{0, 0, 1920, 1080};
    require(in_view({1920, 0, 1920, 1080}, game, false, false), "on another display");
    require(in_view({1500, 100, 800, 500}, game, false, false), "partly behind the game");
    require(!in_view({100, 100, 800, 500}, game, false, false), "completely behind the game");
    require(!in_view(game, game, false, false), "exactly behind the game");
    require(in_view({100, 100, 800, 500}, game, false, true), "on top of the game while it has focus");
    require(!in_view({1920, 0, 1920, 1080}, game, true, false), "minimized");
}

void test_rate() {
    // Which game frames get an update, when the clock is read up to 1 ms early or late.
    const auto frames_between = [](int rate, double frame_ms) {
        double due = 0, last = 0;
        std::vector<int> gaps;
        for (int i = 1, previous = 0; i < 400; ++i) {
            const double now = i * frame_ms + (i % 3 - 1);
            if (now < due) continue;
            if (last > 0) gaps.push_back(i - previous);
            previous = i, last = now, due = now + wait_ms(rate);
        }
        return gaps;
    };
    const auto always = [](const std::vector<int>& gaps, int wanted) {
        return !gaps.empty() && std::all_of(gaps.begin(), gaps.end(), [&](int gap) { return gap == wanted; });
    };
    require(always(frames_between(30, 1000.0 / 60), 2), "30 a second: every other frame at 60 FPS");
    require(always(frames_between(20, 1000.0 / 60), 3), "20 a second: every third");
    require(always(frames_between(60, 1000.0 / 60), 1), "60 a second: every frame");
    require(always(frames_between(30, 1000.0 / 30), 1), "never slower than a game at 30 FPS");
    require(wait_ms(0) == wait_ms(kSlowest) && wait_ms(1000) == wait_ms(kFastest), "other values are limited");
}

void test_state_text_and_levels() {
    require(extra_text(53) == "+53" && extra_text(1234) == "+1,234" && extra_text(0) == "0", "extra ammo");
    require(WeaponState{true, 10, 10, 14, 14}.reserve_full() && !WeaponState{true, 10, 10, 13, 14}.reserve_full(), "all that can be carried");
    require(!WeaponState{true, 10, 10, 0, 0}.reserve_full(), "an unknown limit is never reached");
    require(ammo_level({true, 0, 6, 0, 12}) == Level::critical && ammo_level({true, 2, 6, 0, 12}) == Level::low, "none, and less than half a clip");
    require(ammo_level({true, 0, 6, 3, 12}) == Level::good && ammo_level({true, 1, 1, 0, 6}) == Level::good, "half a clip, wherever it is");
    require(std::fabs(recharged_part(0.25f, 0, 1) - 0.25f) < 0.001f, "one charge: the level itself");
    require(std::fabs(recharged_part(0.5f, 1, 3) - 0.5f) < 0.001f, "one of three, and half of the next");
    require(recharged_part(1.0f, 3, 3) == 0 && recharged_part(0, 0, 0) == 0, "nothing to recharge");
    require(recharged_part(0.2f, 1, 3) == 0 && recharged_part(1.0f, 0, 2) == 1, "never outside its segment");
    require(level_of(225, 225) == Level::good && level_of(113, 225) == Level::good, "above half is good");
    require(level_of(112.5f, 225) == Level::low && level_of(57, 225) == Level::low, "half and below is low");
    require(level_of(56.25f, 225) == Level::critical && level_of(0, 0) == Level::critical, "a quarter and below is critical");
    require(with_thousands(0) == "0" && with_thousands(999) == "999" && with_thousands(1000) == "1,000" &&
                with_thousands(564589) == "564,589" && with_thousands(-1234567) == "-1,234,567", "thousands separators");
    require(clock_text(0) == "0:00" && clock_text(59999) == "0:59" && clock_text(198000) == "3:18" &&
                clock_text(3600000) == "60:00", "clocks count whole seconds");
    require(!page_for(1120, 700, 1.0f).small && !page_for(1920, 1080, 1.5f).small, "a monitor gets the full page");
    require(!page_for(960, 1040, 1.0f).small, "so does half of one");
    require(page_for(810, 540, 1.0f).small && page_for(1920, 1080, 2.5f).small, "a small or very dense screen does not");
    for (const auto& [w, h] : {std::pair{1600, 1000}, {2560, 1080}, {960, 1040}, {480, 300}, {500, 900}}) {
        const Page page = page_for(w, h, 1.0f);
        require(std::fabs(page.width / page.height - float(w) / float(h)) < 0.001f, "the page has the window's shape");
        require(page.width >= (page.small ? 539.9f : 1199.9f) && page.height >= (page.small ? 359.9f : 999.9f), "and room for everything");
    }
}

// A font with three characters: A is a square, B the same square moved by a composite glyph, C an octagon-like
// shape made only of curve control points.
std::vector<std::uint8_t> assemble(std::vector<std::pair<const char*, std::vector<std::uint8_t>>> outlines);
std::vector<std::uint8_t> synthetic_font() {
    std::vector<std::uint8_t> glyf, loca;
    const auto p16 = [](std::vector<std::uint8_t>& v, int x) { v.push_back(std::uint8_t(x >> 8)), v.push_back(std::uint8_t(x)); };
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
    return assemble({{"glyf", glyf}, {"loca", loca}});
}

// The same characters in the other format: A with a subroutine for all fonts of the file, B with stems, a mask and a
// subroutine of its own set, C a circle. `cid`: with a table that says which set each character uses.
std::vector<std::uint8_t> synthetic_cff(bool cid) {
    using Bytes = std::vector<std::uint8_t>;
    const auto add = [](Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); };
    const auto code = [](std::initializer_list<int> items) {  // numbers, and operators as 10000 + operator
        Bytes b;
        for (int v : items) {
            if (v >= 10000) b.push_back(std::uint8_t(v - 10000));
            else b.insert(b.end(), {28, std::uint8_t(v >> 8), std::uint8_t(v)});
        }
        return b;
    };
    const auto wide = [](int v) { return Bytes{29, std::uint8_t(v >> 24), std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v)}; };
    const auto list = [&](const std::vector<Bytes>& items) {
        Bytes b{std::uint8_t(items.size() >> 8), std::uint8_t(items.size())};
        if (items.empty()) return b;
        b.push_back(2);
        int at = 1;
        for (std::size_t i = 0; i <= items.size(); ++i) {
            b.insert(b.end(), {std::uint8_t(at >> 8), std::uint8_t(at)});
            if (i < items.size()) at += int(items[i].size());
        }
        for (const Bytes& i : items) add(b, i);
        return b;
    };
    constexpr int op = 10000, kCall = op + 10, kCallGlobal = op + 29, kReturn = op + 11, kEnd = op + 14;
    Bytes b_glyph = code({600, 0, 400, op + 18, 100, 400});  // the width, a stem, and one more that the mask takes along
    add(b_glyph, {19, 0x80});
    add(b_glyph, code({300, 100, op + 21, -107, kCall, kEnd}));
    const Bytes glyphs = list({code({kEnd}), code({100, op + 22, -107, kCallGlobal}), b_glyph,
                               code({300, 400, op + 21, 110, 90, -90, -110, -110, -90, -90, -110, op + 31,
                                     -110, -90, 90, 110, 110, 90, 90, 110, op + 31, kEnd})});
    const Bytes global = list({code({400, 400, -400, op + 7, kEnd})});
    const Bytes local = list({code({400, 400, -400, op + 7, kReturn})});
    Bytes priv = code({4, op + 19});  // its subroutines follow these four bytes
    const Bytes head{1, 0, 4, 1}, names = list({{'x'}}), strings = list({});
    const auto top = [&](int at_glyphs, int at_priv, int at_sets, int at_select) {
        Bytes d;
        if (cid) add(d, code({391, 392, 0, op + 12})), d.push_back(30);
        add(d, wide(at_glyphs)), d.push_back(17);
        if (cid) add(d, wide(at_sets)), add(d, {12, 36}), add(d, wide(at_select)), add(d, {12, 37});
        else add(d, wide(int(priv.size()))), add(d, wide(at_priv)), d.push_back(18);
        return list({d});
    };
    const int start = int(head.size() + names.size() + top(0, 0, 0, 0).size() + strings.size() + global.size());
    const int at_priv = start + int(glyphs.size()), at_sets = at_priv + int(priv.size() + local.size());
    Bytes set = wide(int(priv.size()));
    add(set, wide(at_priv)), set.push_back(18);
    const Bytes sets = list({{}, set}), select{3, 0, 2, 0, 0, 0, 0, 2, 1, 0, 4};  // characters 0 and 1 use set 0, the others set 1
    Bytes out = head;
    for (const Bytes& part : {names, top(start, at_priv, at_sets, at_sets + int(sets.size())), strings, global, glyphs, priv, local}) add(out, part);
    if (cid) add(out, sets), add(out, select);
    return assemble({{"CFF ", out}});
}

std::vector<std::uint8_t> assemble(std::vector<std::pair<const char*, std::vector<std::uint8_t>>> outlines) {
    const auto p16 = [](std::vector<std::uint8_t>& v, int x) { v.push_back(std::uint8_t(x >> 8)), v.push_back(std::uint8_t(x)); };
    const auto p32 = [&](std::vector<std::uint8_t>& v, unsigned x) { p16(v, int(x >> 16)), p16(v, int(x & 0xffff)); };
    std::vector<std::uint8_t> out, head(54), maxp, hhea(36), hmtx, cmap;
    head[18] = 1000 >> 8, head[19] = 1000 & 255;
    p32(maxp, 0x10000), p16(maxp, 4);
    hhea[35] = 2;
    for (int v : {0, 0, 600, 0, 0, 0}) p16(hmtx, v);  // the last width also counts for glyphs 2 and 3
    for (int v : {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x43, 0xffff, 0, 0x41, 0xffff, 1 - 0x41, 1, 0, 0}) p16(cmap, v);
    auto& tables = outlines;
    for (auto& [tag, data] : {std::pair{"cmap", &cmap}, {"head", &head}, {"hhea", &hhea}, {"hmtx", &hmtx}, {"maxp", &maxp}})
        tables.emplace_back(tag, *data);
    p32(out, 0x10000), p16(out, int(tables.size())), p32(out, 0), p16(out, 0);
    std::size_t at = 12 + 16 * tables.size();
    for (const auto& [tag, data] : tables) {
        out.insert(out.end(), tag, tag + 4);
        p32(out, 0), p32(out, unsigned(at)), p32(out, unsigned(data.size()));
        at += data.size();
    }
    for (const auto& [tag, data] : tables) out.insert(out.end(), data.begin(), data.end());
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

void test_cff_font() {
    for (bool cid : {false, true}) {
        const std::string kind = cid ? "several sets: " : "one set: ";
        const auto check = [&](bool ok, const char* what) { require(ok, (kind + what).c_str()); };
        Font font;
        check(font.load(synthetic_cff(cid)) && font.has(U'A') && !font.has(U'D'), "the font loads");
        const GlyphBitmap a = font.render(U'A', 100), b = font.render(U'B', 100);
        check(a.w == 40 && a.h == 40 && a.left == 10 && a.top == 40 && std::fabs(coverage(a) - 1600) < 0.01, "a square from a subroutine");
        check(b.w == 40 && b.h == 40 && b.left == 30 && b.top == 50 && std::fabs(coverage(b) - 1600) < 0.01,
                "stems, masks and widths are skipped, and its own subroutine is used");
        const GlyphBitmap c = font.render(U'C', 100);
        require(c.w == 40 && c.h == 40 && c.left == 10 && c.top == 40, "a circle from curves");
        check(coverage(c) > 1215 && coverage(c) < 1262, "has the area of one");
        check(font.render(U'D', 100).w == 0, "unknown characters draw nothing");
    }
}

void test_damaged_fonts(const std::vector<std::uint8_t>& good) {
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

// ---- the map

void add_floor(std::vector<Triangle>& out, float x0, float z0, float x1, float z1, float y0, float y1) {  // y0 at x0, y1 at x1
    const Point3 a{x0, y0, z0}, b{x1, y1, z0}, c{x1, y1, z1}, d{x0, y0, z1};
    out.push_back({a, b, c});
    out.push_back({a, c, d});
}

bool seen_at(const FloorPlan& plan, Point3 p) { return plan.seen_near(p); }

// Two rooms joined by a corridor, and a third room next to the first one behind a wall.
std::vector<Triangle> rooms() {
    std::vector<Triangle> out;
    add_floor(out, 0, 0, 10, 10, 0, 0);
    add_floor(out, 10, 4, 20, 6, 0, 0);
    add_floor(out, 20, 0, 30, 10, 0, 0);
    add_floor(out, 0, 11.5f, 10, 20, 0, 0);
    return out;
}

void test_floor_outline() {
    std::vector<Triangle> square;
    add_floor(square, 0, 0, 10, 10, 0, 0);
    square.push_back({Point3{0, 0, 0}, {10, 0, 0}, {10, 3, 0}});  // a wall: nothing to see from above
    const FloorPlan plan(square);
    float length = 0, area = 0;
    for (const auto& e : plan.edges()) length += std::hypot(e.b.x - e.a.x, e.b.z - e.a.z);
    for (const auto& piece : plan.pieces()) {
        const auto& t = piece.corners;
        area += std::fabs((t[1].x - t[0].x) * (t[2].z - t[0].z) - (t[2].x - t[0].x) * (t[1].z - t[0].z)) / 2;
    }
    require(std::fabs(length - 40) < 0.01f, "the outline is the four sides, without the diagonal");
    require(std::fabs(area - 100) < 0.01f, "splitting keeps the area");
    require(plan.low().x == 0 && plan.high().z == 10, "the level's size");
    const FloorPlan nothing(std::vector<Triangle>{});
    require(nothing.pieces().empty() && nothing.high().x == 0, "a level without a floor");
}

void test_walking_straight() {
    const FloorPlan plan(rooms());
    require(plan.clear({1, 0, 5}, {29, 0, 5}, {}), "through the corridor");
    require(!plan.clear({1, 0, 1}, {29, 0, 1}, {}), "not beside it");
    require(!plan.clear({5, 0, 5}, {5, 0, 15}, {}), "not through a wall");
    const Barrier door{{15, 0, 3}, {15, 0, 7}};
    require(!plan.clear({1, 0, 5}, {29, 0, 5}, {door}), "a closed door is in the way");
    require(plan.clear({1, 0, 5}, {12, 0, 5}, {door}), "but not before it");
    const Barrier above{{15, 6, 3}, {15, 6, 7}};
    require(plan.clear({1, 0, 5}, {29, 0, 5}, {above}), "a door on another floor is not");

    std::vector<Triangle> stairs;
    add_floor(stairs, 0, 0, 5, 3, 0, 0);
    add_floor(stairs, 5, 0, 11, 3, 0, 3);
    add_floor(stairs, 11, 0, 20, 3, 3, 3);
    add_floor(stairs, 11, 0, 20, 3, 0, 0);  // a room below the upper floor
    const FloorPlan ramp(stairs);
    require(ramp.clear({1, 0, 1.5f}, {19, 3, 1.5f}, {}), "up a ramp");
    require(!ramp.clear({1, 0, 1.5f}, {19, 0, 1.5f}, {}), "which does not lead to the room below");
    float height = 0;
    require(ramp.floor_below({15, 4, 1.5f}, 2, height) && std::fabs(height - 3) < 0.01f, "the upper floor");
    require(ramp.floor_below({15, 1, 1.5f}, 2, height) && std::fabs(height) < 0.01f, "the lower floor");
    require(!ramp.floor_below({-5, 1, 1.5f}, 2, height), "nothing outside the level");
}

void test_seen_areas() {
    FloorPlan plan(rooms());
    require(!seen_at(plan, {5, 0, 5}), "nothing at first");
    const Barrier door{{10, 0, 3}, {10, 0, 7}};
    plan.look_around({5, kPlayerHeight, 5}, {door});
    require(seen_at(plan, {2, 0, 2}) && seen_at(plan, {8, 0, 8}), "the whole room");
    require(!seen_at(plan, {14, 0, 5}), "not behind the closed door");
    require(!seen_at(plan, {5, 0, 16}), "not the next room");
    plan.look_around({5, kPlayerHeight, 5}, {});
    require(seen_at(plan, {14, 0, 5}), "through the open door");
    require(!seen_at(plan, {27, 0, 2}), "not around the corner");

    FloorPlan again(rooms());
    again.keep_seen(plan);
    require(seen_at(again, {5, 0, 5}), "kept when the same level is loaded again");
    std::vector<Triangle> other = rooms();
    add_floor(other, 30, 0, 40, 10, 0, 0);
    FloorPlan different(other);
    different.keep_seen(plan);
    require(!seen_at(different, {5, 0, 5}), "but not for another level");
}

void test_route() {
    const FloorPlan plan(rooms());
    PathGraph graph;
    graph.nodes = {{2, 0, 2}, {8, 0, 5}, {22, 0, 5}, {28, 0, 2}};
    graph.links = {{0, 1}, {1, 2}, {2, 3}};
    const Point3 player{8, kPlayerHeight, 9}, target{28, 1.5f, 1};
    const auto route = find_route(graph, plan, player, target, {});
    require(route.size() >= 4, "through the corridor");
    require(route.front().x == 8 && route.front().y == 0 && route.back().x == 28, "from the player to the target");
    for (const Point3& p : route) require(p.x > 3, "without going back to a node behind the player");
    require(std::fabs(length_of({{0, 0, 0}, {3, 0, 4}, {3, 2, 4}}) - 7) < 0.001f, "its length");
    require(find_route(graph, plan, {1, 1, 1}, {9, 1, 9}, {}).size() == 2, "straight across a room");
    const Barrier door{{15, 0, 3}, {15, 0, 7}};
    require(!find_route(graph, plan, player, target, {door}).empty(), "also through a closed door");
    require(find_route({}, plan, player, target, {}).empty(), "no network, no way");

    PathGraph parts = graph;
    parts.links = {{0, 1}, {2, 3}};
    require(find_route(parts, plan, player, target, {}).empty(), "no way between separate parts");
    join_parts(parts, plan);
    require(!find_route(parts, plan, player, target, {}).empty(), "joined where the floor leads across");

    // Far from the network, there is no route instead of one that leads back to it.
    std::vector<Triangle> shaft = rooms();
    add_floor(shaft, 60, 0, 70, 10, -200, -200);
    const FloorPlan deep(shaft);
    require(find_route(graph, deep, player, {65, -199, 5}, {}).empty(), "nothing leads down the shaft");
    require(find_route(graph, deep, {65, -199, 5}, target, {}).empty(), "nor up");
    require(!find_route(graph, deep, player, {31, 1.5f, 11}, {}).empty(), "but the target may be a little off the floor");

    std::vector<Triangle> floors;
    add_floor(floors, 0, 0, 10, 3, 0, 0);
    add_floor(floors, 0, 0, 10, 3, 9, 9);
    const FloorPlan tower(floors);
    PathGraph lift;
    lift.nodes = {{2, 0, 1.5f}, {2, 9, 1.5f}};
    require(find_route(lift, tower, {1, 1, 1}, {9, 10, 1}, {}).empty(), "no way up");
    add_lifts(lift, {{5, 0, 1.5f}, {5, 9, 1.5f}});
    require(!find_route(lift, tower, {1, 1, 1}, {9, 10, 1}, {}).empty(), "by lift");
}

void test_zero_g_rooms() {
    const RoomView* tank = find_room("03_water_02", {-43, -7, -1});
    require(tank && find_room("03_water_02", {-13, -13, -142}) && tank != find_room("03_water_02", {-13, -13, -142}), "both tanks");
    require(!find_room("03_water_02", {-62, 1, -1}) && !find_room("03_water_02", {56, -2, -90}), "not what is around them");
    require(!find_room("01_gov_01", {-43, -7, -1}), "nor other levels");
    require(find_room("06_titan_reactor_01", {-22, 145, 14}), "the reactor's shaft");

    // Seen along the way through: what is above stays above, and both ends are at the same place.
    const Point3 bottom = tank->place({-43, -9, -1}), top = tank->place({-43, 11, -1});
    require(std::fabs(bottom.z - top.z - 20) < 0.01f && std::fabs(bottom.x - top.x) < 0.01f, "up is up");
    const Point3 in = tank->place({-55, 0, -1}), out = tank->place({-32, 0, -1});
    require(std::fabs(in.x - out.x) < 0.01f && std::fabs(in.z - out.z) < 0.01f, "the doors are behind each other");
    require(std::fabs(in.y - out.y) < 1.6f, "and count as the same floor");

    // Two walls of the ring, seen edge-on, and a corridor outside the room.
    std::vector<Triangle> level;
    level.push_back({Point3{-45, -9, -3}, {-41, -9, -3}, {-41, -9, 1}});
    level.push_back({Point3{-45, 0, 9}, {-41, 0, 9}, {-41, 6, 9}});
    add_floor(level, -100, -1, -60, 1, 0, 0);
    const FloorPlan plan = room_plan(*tank, level);
    require(!plan.pieces().empty() && !plan.edges().empty(), "walls seen edge-on are bands, not lost");
    require(plan.high().z - plan.low().z < 20 && plan.high().x - plan.low().x < 16, "without the corridor");
    require(FloorPlan(level).pieces().size() > 0 && room_plan(*tank, {}).pieces().empty(), "an empty room");
}

void test_map_view() {
    MapView view;
    view.middle_x = 100, view.middle_y = 200, view.scale = 10;
    view.center = {5, 0, 5};
    const auto near = [](std::pair<float, float> p, float x, float y) { return std::fabs(p.first - x) < 0.01f && std::fabs(p.second - y) < 0.01f; };
    require(near(view.place({5, 3, 5}), 100, 200), "the centre");
    require(near(view.place({6, 0, 7}), 110, 220), "x to the right, z down");
    for (const auto& [x, z] : {std::pair{0.0f, 1.0f}, {1.0f, 0.0f}, {-3.0f, 0.0f}, {2.0f, -5.0f}}) {
        view.face_up(x, z);
        const float length = std::hypot(x, z);
        require(near(view.direction(x / length, z / length), 0, -1), "the way the player faces is up");
    }
    view.face_up(0, 1);
    require(near(view.place({6, 0, 5}), 90, 200), "facing z, x is on the left, as in the game");

    require(next_zoom(0, 1, 8) == 3, "zooming in from the whole level always enlarges it");
    require(next_zoom(3, -1, 8) == 0, "and out leads back to it");
    require(next_zoom(3, -1, 2) == 2 && next_zoom(5, 1, 2) == 5 && next_zoom(0, -1, 2) == 0, "one step, up to the ends");
    const Point3 entrance{-3, 0, 20};
    require(!lost_in_maze("04_food_01", entrance, {-3, 1, 15}), "the way to the maze is shown");
    require(lost_in_maze("04_food_01", entrance, {-3, 1, 24}) && lost_in_maze("04_food_01", entrance, {-14, 1, 72}), "but not back to it");
    require(!lost_in_maze("04_food_01", {-14, 0, 150}, {-14, 1, 90}), "the next objective is shown again");
    require(!lost_in_maze("04_food_02", entrance, {-3, 1, 24}), "only in that level");
    require(other_zoom(4, 4, 2) == 0 && other_zoom(0, 4, 2) == 4, "the RIG button goes to the whole level and back");
    require(other_zoom(0, 2, 8) == 3, "back to a level that is really closer");
    require(other_zoom(0, 1, 2) == 1 && other_zoom(0, 5, 27) == 0, "from the first level to the last, or nowhere");
    const FloorPlan plan(rooms());
    require(std::fabs(fit_scale(plan, 300, 400) - 10) < 0.01f, "the whole level fits");
    const FloorPlan longest({{Point3{0, 0, 0}, {1145, 0, 0}, {0, 0, 97}}});  // Chapter 10's, on the small page
    require(fit_scale(longest, 370, 270) * 1145 < 370.1f, "even the longest one");
}

}  // namespace

int main() {
    try {
        test_choice_round_trip();
        test_placement();
        test_window_rect();
        test_rect_text();
        test_events_and_focus();
        test_in_view();
        test_rate();
        test_state_text_and_levels();
        test_font();
        test_cff_font();
        for (const auto& font : {synthetic_font(), synthetic_cff(false), synthetic_cff(true)}) test_damaged_fonts(font);
        test_floor_outline();
        test_walking_straight();
        test_seen_areas();
        test_route();
        test_zero_g_rooms();
        test_map_view();
        std::cout << "companion tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "companion tests failed: " << e.what() << "\n";
        return 1;
    }
}
