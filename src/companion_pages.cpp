#include "companion_pages.h"

#include <algorithm>
#include <cmath>

#include "companion_map_page.h"
#include "survival_mode_core.h"

namespace companion {
namespace {

using namespace colors;

Color level_color(Level level) { return level == Level::good ? kBlue : level == Level::low ? kAmber : kRed; }

Color number_color(float value, float max) {
    const Level level = level_of(value, max);
    return level == Level::good ? kBright : level_color(level);
}

std::string number(float v) { return with_thousands(int(std::ceil(v))); }

// The part of a convex polygon below a height.
std::vector<Vec> below(const std::vector<Vec>& points, float y) {
    std::vector<Vec> out;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Vec a = points[i], b = points[(i + 1) % points.size()];
        if (a.y >= y) out.push_back(a);
        if ((a.y >= y) != (b.y >= y)) out.push_back({a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y), y});
    }
    return out;
}

// Health as the lit spine on the back of the RIG. (x, y) is its top centre.
constexpr int kVertebrae = 7;
void spine(Canvas& c, float x, float y, float s, float health, float health_max) {
    const float fraction = health_max > 0 ? std::clamp(health / health_max, 0.0f, 1.0f) : 0.0f;
    const Color lit = level_color(level_of(health, health_max));
    for (int i = 0; i < kVertebrae; ++i) {
        const float top = y + float(i) * 88 * s, w = (62 - std::fabs(float(i) - 1.6f) * 3.2f) * s;
        for (const float side : {-1.0f, 1.0f}) {
            const float e = w + 34 * s;
            const std::vector<Vec> rib = {{x + side * e, top + 10 * s}, {x + side * (e - 26 * s), top + 16 * s},
                                          {x + side * (e - 26 * s), top + 46 * s}, {x + side * e, top + 37 * s}};
            c.polygon(rib, kPanel);
            c.outline(rib, 2 * s, kLine);
        }
        const std::vector<Vec> bone = {{x - w, top + 4 * s},          {x - w * 0.45f, top}, {x + w * 0.45f, top},
                                       {x + w, top + 4 * s},          {x + w * 0.72f, top + 58 * s},
                                       {x, top + 74 * s},             {x - w * 0.72f, top + 58 * s}};
        const float filled = std::clamp(fraction * kVertebrae - float(kVertebrae - 1 - i), 0.0f, 1.0f);
        const std::vector<Vec> part = filled > 0 ? below(bone, top + 74 * s * (1 - filled)) : std::vector<Vec>{};
        if (part.size() > 2) c.glow(part, 26 * s, lit.faded(0.34f));
        c.polygon(bone, {10, 29, 40});
        if (part.size() > 2) c.polygon(part, lit);
        if (filled >= 1.0f) {
            c.polygon({{x - w * 0.5f, top + 12 * s}, {x + w * 0.5f, top + 12 * s}, {x, top + 52 * s}}, Color{255, 255, 255, 105});
        }
        c.outline(bone, 2.5f * s, filled > 0 ? lit.faded(0.75f) : kLine);
    }
}

// Stasis as the crescent beside the spine, one segment for each charge. The next one fills while it recharges.
constexpr Color kRecharging{84, 150, 182};
void stasis_gauge(Canvas& c, Vec center, float radius, float width, float number_size, const State& state) {
    constexpr float kFrom = 155, kSweep = 230;
    const int n = std::max(1, state.stasis_max);
    const float each = kSweep / float(n), gap = n > 1 ? 3.0f : 0.0f;
    for (int i = 0; i < n; ++i) {
        const float a = kFrom + each * float(i);
        const float from = a + gap, to = a + each - gap;
        c.arc(center, radius, width, from, to, i < state.stasis ? kText : kEmpty);
        if (i == state.stasis) c.arc(center, radius, width, from, from + (to - from) * state.stasis_recharged, kRecharging);
    }
    c.text(center.x, center.y + number_size * 0.36f, number_size, std::to_string(state.stasis),
           state.stasis ? kBright : kAmber, Align::center);
}

// The same for the small layouts, which only have a number: a line that fills.
void stasis_line(Canvas& c, float x, float y, float w, const State& state) {
    if (state.stasis >= state.stasis_max) return;
    c.rect(x, y, w, 4, kEmpty);
    c.rect(x, y, w * state.stasis_recharged, 4, kRecharging);
}

struct ClipColors {
    Color number, bar;
};
ClipColors clip_colors(const WeaponState& w) {
    if (w.clip == 0) return {kRed, kRed};
    if (w.clip_size > 1 && w.clip * 4 <= w.clip_size) return {kAmber, kAmber};
    return {kBright, kBlue};
}

void clip_bar(Canvas& c, float x, float y, float w, float h, const WeaponState& weapon) {
    const int n = weapon.clip_size;
    if (n <= 0) return;
    const Color on = clip_colors(weapon).bar;
    if (n > 30) {
        c.rect(x, y, w, h, kEmpty);
        c.rect(x, y, w * float(weapon.clip) / float(n), h, on);
        return;
    }
    const float gap = std::min(6.0f, w / float(n) * 0.35f), each = std::min(20.0f, (w - gap * float(n - 1)) / float(n));
    const float slant = std::min(4.0f, each * 0.3f);
    for (int i = 0; i < n; ++i) {
        const float a = x + float(i) * (each + gap);
        c.polygon({{a + slant, y}, {a + each, y}, {a + each - slant, y + h}, {a, y + h}}, i < weapon.clip ? on : kEmpty);
    }
}

const survival_core::Scheduler::ComboLevel* next_level(int combo) {
    for (const auto& level : survival_core::Scheduler::kComboLevels) {
        if (combo < level.hits) return &level;
    }
    return nullptr;
}

std::string bonus_text(const SurvivalState& s) {
    const auto* next = next_level(s.combo);
    if (!next) return "Every combo bonus earned";
    const std::string reward = "+" + with_thousands(next->credits) + " Credits, " +
                               (s.timed ? "+" + std::to_string(next->time_ms / 1000) + " s" : "+" + std::to_string(next->health) + " health");
    return s.combo ? std::to_string(next->hits - s.combo) + " more: " + reward : std::to_string(next->hits) + " hits: " + reward;
}

// Hits so far against the five bonus levels.
void combo_bar(Canvas& c, float x, float y, float w, float h, const SurvivalState& s, float label_size) {
    const auto& levels = survival_core::Scheduler::kComboLevels;
    const float most = float(levels.back().hits), filled = w * std::min(1.0f, float(s.combo) / most);
    c.rect(x, y, w, h, {15, 42, 56});
    c.rect(x, y, filled, h, kBlue);
    for (const auto& level : levels) {
        const float at = x + w * float(level.hits) / most;
        const Color color = s.combo >= level.hits ? kBright : kDim;
        c.rect(at - h * 0.11f, y - h * 0.3f, h * 0.11f, h * 1.6f, color);
        if (label_size > 0) {
            const bool last = &level == &levels.back();
            c.text(at, y + h + label_size * 1.55f, label_size, std::to_string(level.hits), color, last ? Align::right : Align::center);
        }
    }
    if (s.combo > 0 && filled < w) c.rect(x + filled - h * 0.1f, y - h * 0.4f, h * 0.2f, h * 1.8f, kBright);
}

void value(Canvas& c, float x, float y, const std::string& label, const std::string& text, Color color = kBright,
           Align align = Align::left) {
    c.text(x, y, 22, label, kDim, align);
    c.text(x, y + 52, 42, text, color, align);
}

std::string weapon_name(const State& state) {
    return state.current_weapon < 0 ? "" : kWeaponNames[std::size_t(state.current_weapon)];
}

// Oxygen while there is no air, otherwise Stasis.
void oxygen_gauge(Canvas& c, Vec center, float radius, const State& state) {
    constexpr float kFrom = 130, kSweep = 280;
    const float fraction = state.oxygen_max > 0 ? state.oxygen / state.oxygen_max : 0.0f;
    const Level level = level_of(state.oxygen, state.oxygen_max);
    const Color color = level_color(level);
    c.arc(center, radius, 26, kFrom, kFrom + kSweep, kEmpty);
    c.arc(center, radius, 46, kFrom, kFrom + kSweep * fraction, color.faded(0.18f));
    c.arc(center, radius, 26, kFrom, kFrom + kSweep * fraction, color);
    c.text(center.x, center.y + 32, 86, clock_text(std::uint64_t(state.oxygen * 1000)), level == Level::good ? kBright : color,
           Align::center, true);
    c.text(center.x, center.y + 192, 28, level == Level::good ? "Oxygen" : "Oxygen low", level == Level::good ? kText : color,
           Align::center);
    if (state.oxygen_station_m >= 0) {
        c.text(center.x, center.y + 234, 23, "Nearest station " + std::to_string(int(std::lround(state.oxygen_station_m))) + " m",
               kDim, Align::center);
    }
}

// ---------------------------------------------------------------- 1600 x 1000 layouts

void story_wide(Canvas& c, const State& s) {
    spine(c, 196, 182, 1.1f, s.health, s.health_max);
    c.text(326, 298, 116, number(s.health), number_color(s.health, s.health_max));
    c.text(330, 346, 25, "of " + number(s.health_max) + " health", kDim);
    if (s.stasis_max > 0) {
        stasis_gauge(c, {418, 736}, 78, 20, 70, s);
        c.text(418, 850, 25, s.stasis_max == 1 ? "Stasis charge" : "Stasis charges", kDim, Align::center);
    }
    if (!s.objective.empty()) {
        c.text(600, 200, 22, "Objective", kDim);
        float y = 252;
        for (const std::string& line : c.wrap(38, s.objective, 930, 2)) c.text(600, y, 38, line, kBright), y += 50;
    }
    float y = 372;
    for (std::size_t i = 0; i < s.weapons.size(); ++i) {
        const WeaponState& w = s.weapons[i];
        if (!w.owned) continue;
        const bool current = int(i) == s.current_weapon;
        if (current) c.rect(600, y, 938, 98, kBlue.faded(0.16f));
        c.rect(600, y, 938, 1.6f, current ? kBlue : kLine.faded(0.7f));
        c.text(634, y + 61, 30, kWeaponNames[i], current ? kBright : kText);
        c.text(1086, y + 69, 54, std::to_string(w.clip), clip_colors(w).number, Align::right);
        clip_bar(c, 1116, y + 36, 268, 26, w);
        c.text(1504, y + 61, 30, with_thousands(w.reserve), kDim, Align::right);
        y += 98;
    }
    value(c, 634, 842, "Credits", with_thousands(s.credits));
    value(c, 934, 842, "Power Nodes", with_thousands(s.nodes));
}

void survival_wide(Canvas& c, const State& s) {
    const SurvivalState& v = s.survival;
    spine(c, 196, 182, 1.0f, s.health, s.health_max);
    c.text(196, 868, 74, number(s.health), number_color(s.health, s.health_max), Align::center);
    c.text(196, 908, 25, "of " + number(s.health_max) + " health", kDim, Align::center);
    const bool hurry = v.timed && v.clock_ms <= 30000;
    c.text(422, 336, 196, clock_text(v.clock_ms), hurry ? kAmber : kBright, Align::left, true);
    const std::string combo = std::to_string(v.combo);
    c.text(424, 538, 136, combo, v.combo ? kBright : kEmpty, Align::left, true);
    const float after = 424 + c.text_width(136, combo, true) + 26;
    c.text(after, 488, 34, "hit combo", v.combo ? kBright : kDim);
    c.text(after, 534, 25, bonus_text(v), v.combo ? kText : kDim);
    c.rect(430, 601, 650, 6, kEmpty);  // time left to land the next hit
    c.rect(430, 601, 650 * std::clamp(float(v.combo_ms) / float(std::max(1, v.combo_window_ms)), 0.0f, 1.0f), 6, kBright);
    combo_bar(c, 430, 640, 650, 26, v, 24);
    if (s.oxygen_in_use) {
        oxygen_gauge(c, {1336, 420}, 150, s);
    } else if (s.stasis_max > 0) {
        stasis_gauge(c, {1336, 440}, 130, 28, 110, s);
        c.text(1336, 590, 28, s.stasis_max == 1 ? "Stasis charge" : "Stasis charges", kDim, Align::center);
    }
    c.rect(430, 789, 1108, 1.6f, kLine);
    c.text(430, 842, 22, "Score", kDim);
    c.text(430, 894, 42, with_thousands(v.score), kBright, Align::left, true);  // counts up all the time in Endless
    value(c, 690, 842, "Best total", with_thousands(v.best_score), kDim);
    value(c, 930, 842, "Kills", with_thousands(v.kills));
    value(c, 1080, 842, "Credits earned", with_thousands(v.credits));
    if (s.current_weapon >= 0) {
        const WeaponState& w = s.weapons[std::size_t(s.current_weapon)];
        const std::string reserve = " / " + with_thousands(w.reserve);
        value(c, 1538, 842, weapon_name(s), reserve, kDim, Align::right);
        c.text(1538 - c.text_width(42, reserve), 894, 42, std::to_string(w.clip), clip_colors(w).number, Align::right);
    }
}

// ---------------------------------------------------------------- 540 x 360 layouts

void small_weapon(Canvas& c, const State& s, float x, float y) {
    if (s.current_weapon < 0) return;
    const WeaponState& w = s.weapons[std::size_t(s.current_weapon)];
    c.text(x, y, 44, std::to_string(w.clip), clip_colors(w).number, Align::center);
    c.text(x, y + 25, 19, "of " + std::to_string(w.clip_size) + "  +" + with_thousands(w.reserve), kDim, Align::center);
}

void story_small(Canvas& c, const State& s) {
    spine(c, 62, 80, 0.42f, s.health, s.health_max);
    c.text(136, 138, 76, number(s.health), number_color(s.health, s.health_max));
    c.text(139, 166, 21, "of " + number(s.health_max) + " health", kDim);
    c.rect(338, 78, 1.2f, 116, kLine);
    small_weapon(c, s, 440, 122);
    c.text(440, 182, 21, weapon_name(s), kText, Align::center);
    c.rect(136, 212, 384, 1.2f, kLine);
    float y = 244;
    for (const std::string& line : c.wrap(23, s.objective, 384, 2)) c.text(136, y, 23, line, kBright), y += 29;
    c.text(136, 334, 21, "Stasis " + std::to_string(s.stasis) + " of " + std::to_string(s.stasis_max), s.stasis ? kText : kAmber);
    stasis_line(c, 136, 342, 120, s);
    c.text(520, 334, 21, with_thousands(s.credits) + " Credits", kDim, Align::right);
}

void survival_small(Canvas& c, const State& s) {
    const SurvivalState& v = s.survival;
    spine(c, 62, 76, 0.36f, s.health, s.health_max);
    c.text(62, 336, 34, number(s.health), number_color(s.health, s.health_max), Align::center);
    c.text(138, 148, 96, clock_text(v.clock_ms), v.timed && v.clock_ms <= 30000 ? kAmber : kBright, Align::left, true);
    const std::string combo = std::to_string(v.combo);
    c.text(140, 226, 58, combo, v.combo ? kBright : kEmpty, Align::left, true);
    c.text(140 + c.text_width(58, combo, true) + 12, 224, 23, "hit combo", v.combo ? kText : kDim);
    c.rect(144, 244, 250 * std::clamp(float(v.combo_ms) / float(std::max(1, v.combo_window_ms)), 0.0f, 1.0f), 4, kBright);
    combo_bar(c, 144, 262, 250, 14, v, 0);
    c.text(144, 306, 20, next_level(v.combo) ? "Next bonus at " + std::to_string(next_level(v.combo)->hits) : bonus_text(v), kDim);
    c.text(144, 336, 20, "Score " + with_thousands(v.score), kText);
    c.rect(412, 74, 1.2f, 268, kLine);
    if (s.oxygen_in_use) {
        const Color color = number_color(s.oxygen, s.oxygen_max);
        c.text(474, 112, 42, clock_text(std::uint64_t(s.oxygen * 1000)), color, Align::center, true);
        c.text(474, 137, 20, "Oxygen", level_of(s.oxygen, s.oxygen_max) == Level::good ? kDim : color, Align::center);
    } else {
        c.text(474, 112, 42, std::to_string(s.stasis), s.stasis ? kBright : kAmber, Align::center);
        c.text(474, 137, 20, "Stasis", kDim, Align::center);
        stasis_line(c, 444, 144, 60, s);
    }
    small_weapon(c, s, 474, 211);
    c.text(474, 309, 42, std::to_string(v.kills), kBright, Align::center);
    c.text(474, 335, 20, "Kills", kDim, Align::center);
}

// ---------------------------------------------------------------- the map with what surrounds it

// Collects what can be clicked, in window pixels.
struct Buttons {
    Canvas& c;
    std::vector<Button> all;
    void add(float x, float y, float w, float h, Action action) {
        const Vec a = c.to_window({x, y}), b = c.to_window({x + w, y + h});
        all.push_back({{a.x, a.y, b.x - a.x, b.y - a.y}, action});
    }
};

void map_button(Buttons& buttons, float x, float y, float w, float h, const std::string& label, bool on, Action action) {
    Canvas& c = buttons.c;
    c.rect(x, y, w, h, kPanel);
    c.outline({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}, 2, on ? kText : kLine);
    const Color color = on ? kBright : kDim;
    const Vec middle{x + w * 0.5f, y + h * 0.5f};
    if (action == Action::zoom_in || action == Action::zoom_out) {
        const float arm = h * 0.2f, width = h * 0.09f;
        c.line({middle.x - arm, middle.y}, {middle.x + arm, middle.y}, width, color);
        if (action == Action::zoom_in) c.line({middle.x, middle.y - arm}, {middle.x, middle.y + arm}, width, color);
    } else {
        const float size = h * 0.4f;
        c.text(middle.x, middle.y + size * 0.36f, size, label, color, Align::center);
    }
    buttons.add(x, y, w, h, action);
}

void map_buttons(Buttons& buttons, const State& s, const MapOptions& o, float x, float y, float w, float h, float gap, bool stacked) {
    const int zoom = o.zoom(s);
    const bool can_out = zoom > 0, can_in = zoom + 1 < int(kZoomScales.size());
    const float half = (w - gap) * 0.5f;
    map_button(buttons, x, y, half, h, "", can_out, Action::zoom_out);
    map_button(buttons, x + half + gap, y, half, h, "", can_in, Action::zoom_in);
    y += h + gap;
    const auto state = [&](const char* name, bool on) { return stacked ? std::string(name) : name + std::string(on ? " on" : " off"); };
    const bool turning = o.turns(s);
    map_button(buttons, x, y, w, h, state("Rotate", turning), turning, Action::turn_map);
    if (s.survival.active) return;
    map_button(buttons, x, y + h + gap, w, h, state("Enemies", o.story_enemies), o.story_enemies, Action::show_enemies);
}

std::string distance_text(const MapState& map) { return std::to_string(int(std::lround(map.target_m))) + " m"; }

void map_wide(Buttons& buttons, const State& s, const MapOptions& o) {
    Canvas& c = buttons.c;
    draw_map(c, s, o, kWideMap, 1.0f);
    const Color shade = kBackground.faded(0.82f);  // the level goes on below the text around the map
    c.rect(-2000, -2000, 5600, 2126, shade);
    c.rect(1396, 126, 2000, 727, shade);
    c.rect(-2000, 853, 5600, 1200, kBackground);
    c.rect(56, 853, 1488, 1.6f, kLine);
    map_buttons(buttons, s, o, 56, 140, 170, 58, 10, false);
    spine(c, 1478, 160, 0.5f, s.health, s.health_max);
    c.text(1478, 512, 38, number(s.health), number_color(s.health, s.health_max), Align::center);
    if (s.stasis_max > 0) {
        stasis_gauge(c, {1478, 606}, 40, 10, 38, s);
        c.text(1478, 674, 21, "Stasis", kDim, Align::center);
    }
    if (s.oxygen_in_use) {
        const Color color = number_color(s.oxygen, s.oxygen_max);
        c.text(1478, 752, 38, clock_text(std::uint64_t(s.oxygen * 1000)), color, Align::center, true);
        c.text(1478, 784, 21, "Oxygen", kDim, Align::center);
    }
    if (s.survival.active) return draw_legend(c, 84, 916, 1432, 24);
    float right = 1516;
    if (s.map.has_target) {
        const std::string text = distance_text(s.map);
        c.text(right, 918, 32, text, kAmber, Align::right);
        right -= c.text_width(32, text) + 40;
    }
    const auto lines = c.wrap(30, s.objective, right - 84, 2);
    for (std::size_t i = 0; i < lines.size(); ++i) c.text(84, (lines.size() > 1 ? 902 : 918) + float(i) * 36, 30, lines[i], kBright);
}

void map_small(Buttons& buttons, const State& s, const MapOptions& o) {
    Canvas& c = buttons.c;
    float right = 526;
    const std::string distance = !s.survival.active && s.map.has_target ? distance_text(s.map) : "";
    // At least three digits wide, so that the line breaks stay the same on the way there.
    if (!distance.empty()) right -= std::max(c.text_width(21, distance), c.text_width(21, "888 m")) + 16;
    const auto lines = s.survival.active ? std::vector<std::string>{} : c.wrap(20, s.objective, right - 14, 2);
    // A long objective takes a second line from the map.
    const float extra = lines.size() > 1 ? 24.0f : 0.0f, bar = 318 - extra;
    MapArea area = kSmallMap;
    area.h -= extra;
    draw_map(c, s, o, area, 0.62f);
    c.rect(-1000, 54, 1080, 300, kBackground.faded(0.82f));
    c.rect(-1000, bar, 2600, 900, kBackground);
    c.rect(0, bar, 540, 1.2f, kLine);
    map_buttons(buttons, s, o, 448, 66, 84, 40, 6, true);
    c.text(14, 94, 34, number(s.health), number_color(s.health, s.health_max));
    c.text(14, 116, 17, "Health", kDim);
    c.text(14, 154, 30, std::to_string(s.stasis), s.stasis ? kBright : kAmber);
    c.text(14, 175, 17, "Stasis", kDim);
    stasis_line(c, 14, 181, 50, s);
    if (s.oxygen_in_use) {
        c.text(14, 213, 30, clock_text(std::uint64_t(s.oxygen * 1000)), number_color(s.oxygen, s.oxygen_max), Align::left, true);
        c.text(14, 234, 17, "Oxygen", kDim);
    }
    if (s.survival.active) {
        const SurvivalState& v = s.survival;
        c.text(14, 348, 27, clock_text(v.clock_ms), v.timed && v.clock_ms <= 30000 ? kAmber : kBright, Align::left, true);
        c.text(270, 347, 21, "Combo " + std::to_string(v.combo), v.combo ? kText : kDim, Align::center);
        c.text(526, 347, 21, with_thousands(v.score), kText, Align::right);
        return;
    }
    c.text(526, 347 - extra * 0.5f, 21, distance, kAmber, Align::right);
    for (std::size_t i = 0; i < lines.size(); ++i) c.text(14, 347 - extra + float(i) * 24, 20, lines[i], kBright);
}

// The top right corner: what is being played, or how the Survival run is going while its page is not open.
void header(Canvas& c, const State& s, Page page) {
    const auto& v = s.survival;
    if (v.active && page == Page::map) {
        float x = 1544;
        const auto pair = [&](const char* label, const std::string& text) {
            c.text(x, 85, 25, text, kBright, Align::right, true);
            x -= c.text_width(25, text, true) + 10;
            c.text(x, 85, 25, label, kDim, Align::right);
            x -= c.text_width(25, label) + 34;
        };
        pair("Score", with_thousands(v.score));
        pair("Combo", std::to_string(v.combo));
        pair("Wave", std::to_string(v.wave));
        c.text(x, 88, 46, clock_text(v.clock_ms), v.timed && v.clock_ms <= 30000 ? kAmber : kBright, Align::right, true);
        return;
    }
    const std::string bright = v.active ? v.arena : s.title;
    const std::string dim = v.active ? "Wave " + std::to_string(v.wave) + "    " + (v.timed ? "5 Minutes to Kill" : "Endless") : s.chapter;
    c.text(1544, 85, 25, bright, kBright, Align::right);
    c.text(1544 - c.text_width(25, bright) - 34, 85, 25, dim, kDim, Align::right);
}

// ---------------------------------------------------------------- the window around the page

void window_frame(Canvas& c, float w, float h, float u) {
    const float m = 24 * u, k = 34 * u, n = w * 0.36f, d = 10 * u;
    c.outline({{m + k, m}, {n, m}, {n + 14 * u, m + d}, {w - n - 14 * u, m + d}, {w - n, m}, {w - m - k, m}, {w - m, m + k},
               {w - m, h - m - k}, {w - m - k, h - m}, {w - n, h - m}, {w - n - 14 * u, h - m - d}, {n + 14 * u, h - m - d},
               {n, h - m}, {m + k, h - m}, {m, h - m - k}, {m, m + k}}, 2 * u, kLine);
    c.outline({{m, m + k + 60 * u}, {m, m + k}, {m + k, m}, {m + k + 60 * u, m}}, 4 * u, kText, false);
    c.outline({{w - m, h - m - k - 60 * u}, {w - m, h - m - k}, {w - m - k, h - m}, {w - m - k - 60 * u, h - m}}, 4 * u, kText, false);
}

}  // namespace

bool zoom_map(MapOptions& options, const State& s, int step, bool small) {
    if (!s.map.floor) return false;
    const MapArea& area = small ? kSmallMap : kWideMap;
    int& level = options.zoom(s);
    const int wanted = next_zoom(level, step, fit_scale(*s.map.floor, area.w, area.h));
    if (wanted == level) return false;
    level = wanted;
    return true;
}

std::vector<Button> draw_page(Canvas& c, const State& s, Page page, const MapOptions& options, bool small) {
    c.begin(kBackground);
    const Vec size = small ? Vec{540, 360} : Vec{1600, 1000};
    const float u = std::min(c.width() / size.x, c.height() / size.y);
    const Vec origin{(c.width() - size.x * u) * 0.5f, (c.height() - size.y * u) * 0.5f};
    c.set_view(origin, u);
    Buttons buttons{c, {}};

    const auto note = [&](const char* text) { c.text(size.x * 0.5f, size.y * 0.54f, small ? 23 : 32, text, kDim, Align::center); };
    if (page == Page::map) {
        if (!s.playing) note("Load a game to see the map");
        else if (!s.map.floor || s.map.floor->pieces().empty()) note("There is no map of this area");
        else (small ? map_small : map_wide)(buttons, s, options);
    } else if (!s.playing) {
        note("Load a game to see your stats");
    } else if (s.survival.active) {
        (small ? survival_small : survival_wide)(c, s);
    } else {
        (small ? story_small : story_wide)(c, s);
    }
    if (!small) {
        if (s.playing) header(c, s, page);
        c.set_view({}, 1.0f);
        window_frame(c, c.width(), c.height(), u);
        c.set_view(origin, u);
    }

    struct Tab {
        const char* name;
        Page page;
        Action action;
    };
    float x = small ? 0.0f : 56.0f;
    for (const Tab& tab : {Tab{"Map", Page::map, Action::show_map}, Tab{"Stats", Page::stats, Action::show_stats}}) {
        const float w = small ? 270.0f : 170.0f, h = small ? 54.0f : 64.0f, y = small ? 0.0f : 44.0f, cut = small ? 0.0f : 18.0f;
        const bool on = tab.page == page;
        c.polygon({{x, y}, {x + w - cut, y}, {x + w, y + cut}, {x + w, y + h}, {x + cut, y + h}, {x, y + h - cut}}, on ? kText : kPanel);
        c.text(x + w * 0.5f, y + h * 0.5f + 9.5f, small ? 25 : 27, tab.name, on ? kInk : kDim, Align::center);
        buttons.add(x, y, w, h, tab.action);
        x += w + (small ? 0.0f : 14.0f);
    }
    c.end();
    return std::move(buttons.all);
}

}  // namespace companion
