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

// The same for the small layout, which only has a number: a line that fills.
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
void combo_bar(Canvas& c, float x, float y, float w, float h, const SurvivalState& s) {
    const auto& levels = survival_core::Scheduler::kComboLevels;
    const float most = float(levels.back().hits), filled = w * std::min(1.0f, float(s.combo) / most);
    c.rect(x, y, w, h, {15, 42, 56});
    c.rect(x, y, filled, h, kBlue);
    for (const auto& level : levels) {
        const float at = x + w * float(level.hits) / most;
        const Color color = s.combo >= level.hits ? kBright : kDim;
        c.rect(at - h * 0.11f, y - h * 0.3f, h * 0.11f, h * 1.6f, color);
    }
    if (s.combo > 0 && filled < w) c.rect(x + filled - h * 0.1f, y - h * 0.4f, h * 0.2f, h * 1.8f, kBright);
}

// How much of the extra ammo that can be carried is there. It fills upwards.
void extra_bar(Canvas& c, float x, float y, float w, float h, const WeaponState& weapon) {
    if (weapon.reserve_max <= 0) return;
    const float filled = h * std::min(1.0f, float(weapon.reserve) / float(weapon.reserve_max));
    c.rect(x, y, w, h, kEmpty);
    c.rect(x, y + h - filled, w, filled, weapon.reserve_full() ? kBright : kDim);
}
Color extra_color(const WeaponState& weapon) { return weapon.reserve_full() ? kBright : kDim; }

std::string weapon_name(const State& state) {
    return state.current_weapon < 0 ? "" : kWeaponNames[std::size_t(state.current_weapon)];
}

// Oxygen is always shown: the time left, or a grey infinity sign while there is air. The game's font has no such sign.
constexpr Color kInactive{74, 114, 131};
Color oxygen_label(const State& s) { return s.oxygen_in_use ? kDim : kInactive; }
void oxygen(Canvas& c, const State& s, float x, float y, float size, Align align) {
    if (s.oxygen_in_use) {
        c.text(x, y, size, clock_text(std::uint64_t(s.oxygen * 1000)), number_color(s.oxygen, s.oxygen_max), align, true);
        return;
    }
    const float half = size * 0.62f, middle = align == Align::center ? x : x + half + size * 0.06f;
    std::vector<Vec> loop;
    for (int i = 0; i < 48; ++i) {
        const float a = float(i) * 6.2831853f / 48, d = 1 + std::sin(a) * std::sin(a);
        loop.push_back({middle + half * std::cos(a) / d, y - size * 0.36f + half * 1.25f * std::sin(a) * std::cos(a) / d});
    }
    c.outline(loop, size * 0.105f, kInactive);
}

Color clock_color(const SurvivalState& v) { return v.timed && v.clock_ms <= 30000 ? kAmber : kBright; }
// Empty without a target.
std::string distance_text(const MapState& map) {
    return map.target_unknown ? "?" : map.has_target ? std::to_string(int(std::lround(map.target_m))) + " m" : "";
}

// Otherwise a map without enemies could look safe.
constexpr const char* kEnemiesHidden = "Enemies hidden";
bool enemies_hidden(const State& s, const MapOptions& o) { return !s.survival.active && !o.story_enemies; }

bool has_map(const State& s) { return s.map.floor && !s.map.floor->pieces().empty(); }
constexpr const char* kNoMap = "There is no map of this area";

// ---------------------------------------------------------------- 1600 x 1000

constexpr float kBand = 822;       // where the bottom band begins
constexpr float kRailX = 1472;     // the middle of the right column
constexpr float kWeaponsX = 940;   // the right half of the band
constexpr MapArea kStoryMap{60, 118, 1320, kBand - 128}, kSurvivalMap{470, 122, 890, kBand - 136};

// The level goes on, dimmed, below what surrounds the map.
void surround(Canvas& c, float left, float right) {
    const Color shade = kBackground.faded(0.82f);
    c.rect(-2000, -2000, 5600, 2112, shade);
    c.rect(-2000, 112, 2000 + left, kBand - 112, shade);
    c.rect(right, 112, 2000, kBand - 112, shade);
    c.rect(-2000, kBand, 5600, 1500, kBackground);
    c.rect(56, kBand, 1488, 1.6f, kLine);
    c.rect(908, kBand + 18, 1.6f, 116, kLine);
}

void title(Canvas& c, const std::string& dim, const std::string& bright) {
    c.text(72, 86, 27, dim, kDim);
    c.text(72 + (dim.empty() ? 0.0f : c.text_width(27, dim) + 22), 86, 27, bright, kBright);
}

void body(Canvas& c, const State& s) {
    spine(c, kRailX, 138, 0.52f, s.health, s.health_max);
    c.text(kRailX, 512, 50, number(s.health), number_color(s.health, s.health_max), Align::center);
    c.text(kRailX, 541, 21, "Health", kDim, Align::center);
    if (s.stasis_max > 0) {
        stasis_gauge(c, {kRailX, 612}, 40, 10, 38, s);
        c.text(kRailX, 676, 21, "Stasis", kDim, Align::center);
    }
    oxygen(c, s, kRailX, 742, 42, Align::center);
    c.text(kRailX, 771, 21, "Oxygen", oxygen_label(s), Align::center);
    if (s.oxygen_station_m >= 0) {
        c.text(kRailX, 800, 19, "Station " + std::to_string(int(std::lround(s.oxygen_station_m))) + " m", kText, Align::center);
    }
}

// The weapon in hand, and below it all the ammo of each of the others.
void weapons(Canvas& c, const State& s) {
    if (s.current_weapon >= 0) {
        const WeaponState& w = s.weapons[std::size_t(s.current_weapon)];
        c.text(kWeaponsX, kBand + 38, 24, weapon_name(s), kText);
        c.text(kWeaponsX - 2, kBand + 95, 58, std::to_string(w.clip), clip_colors(w).number);
        clip_bar(c, kWeaponsX + 108, kBand + 62, 330, 28, w);
        c.text(1486, kBand + 92, 34, extra_text(w.reserve), extra_color(w), Align::right);
        extra_bar(c, 1504, kBand + 34, 12, 60, w);
    }
    float x = kWeaponsX;
    for (std::size_t i = 0; i < s.weapons.size(); ++i) {
        const WeaponState& w = s.weapons[i];
        if (!w.owned || int(i) == s.current_weapon) continue;
        const Level level = ammo_level(w);
        const std::string rounds = with_thousands(w.clip + w.reserve);
        c.text(x, kBand + 127, 23, kWeaponNames[i], kDim);
        x += c.text_width(23, kWeaponNames[i]) + 9;
        c.text(x, kBand + 127, 23, rounds, level == Level::good ? kText : level_color(level));
        x += c.text_width(23, rounds) + 30;
    }
}

void story_wide(Canvas& c, const State& s, const MapOptions& o) {
    if (has_map(s)) draw_map(c, s, o, kStoryMap, 1.0f);
    else c.text(720, 480, 32, kNoMap, kDim, Align::center);
    surround(c, 44, 1392);
    if (has_map(s) && enemies_hidden(s, o)) {
        c.rect(60, kBand - 42, c.text_width(21, kEnemiesHidden) + 24, 41, kBackground.faded(0.86f));
        c.text(72, kBand - 14, 21, kEnemiesHidden, kDim);
    }
    title(c, s.chapter, s.title);
    float x = 1528;
    const auto amount = [&](int value, const char* label) {
        c.text(x, 86, 24, label, kDim, Align::right);
        x -= c.text_width(24, label) + 10;
        c.text(x, 86, 27, with_thousands(value), kBright, Align::right);
        x -= c.text_width(27, with_thousands(value)) + 40;
    };
    amount(s.nodes, "Power Nodes");
    amount(s.credits, "Credits");
    body(c, s);
    weapons(c, s);

    const float middle = kBand + 83;
    float right = 876;
    if (const std::string text = distance_text(s.map); !text.empty()) {
        c.text(right, middle, 32, text, kAmber, Align::right);
        right -= std::max(c.text_width(32, text), c.text_width(32, "888 m")) + 30;
    }
    // Two lines, or three smaller ones for the longest translations.
    const bool longer = c.wrap(30, s.objective, right - 76, 3).size() > 2;
    const float size = longer ? 25.0f : 30.0f, step = longer ? 33.0f : 38.0f;
    const auto lines = c.wrap(size, s.objective, right - 76, longer ? 3 : 2);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        c.text(76, middle + (float(i) - float(lines.size() - 1) * 0.5f) * step, size, lines[i], kBright);
    }
}

void survival_wide(Canvas& c, const State& s, const MapOptions& o) {
    const SurvivalState& v = s.survival;
    if (has_map(s)) draw_map(c, s, o, kSurvivalMap, 1.0f);
    else c.text(915, 480, 32, kNoMap, kDim, Align::center);
    surround(c, 440, 1392);
    title(c, v.timed ? "5 Minutes to Kill" : "Endless", v.arena);
    const std::string wave = std::to_string(v.wave);
    c.text(1528, 86, 27, wave, kBright, Align::right);
    c.text(1528 - c.text_width(27, wave) - 12, 86, 27, "Wave", kDim, Align::right);
    body(c, s);
    weapons(c, s);

    constexpr float kLeft = 76, kWidth = 330, kSecond = 270;
    c.text(kLeft - 6, 242, v.clock_ms < 600000 ? 122.0f : 108.0f, clock_text(v.clock_ms), clock_color(v), Align::left, true);
    const std::string combo = std::to_string(v.combo);
    c.text(kLeft - 4, 378, 92, combo, v.combo ? kBright : kEmpty, Align::left, true);
    c.text(kLeft + 14 + c.text_width(92, combo, true), 376, 28, "hit combo", v.combo ? kBright : kDim);
    c.rect(kLeft, 402, kWidth, 5, kEmpty);  // time left to land the next hit
    c.rect(kLeft, 402, kWidth * std::clamp(float(v.combo_ms) / float(std::max(1, v.combo_window_ms)), 0.0f, 1.0f), 5, kBright);
    combo_bar(c, kLeft, 430, kWidth, 20, v);
    const std::string bonus = bonus_text(v);
    c.text(kLeft, 492, 23 * std::min(1.0f, 352 / c.text_width(23, bonus)), bonus, v.combo ? kText : kDim);
    const auto value = [&](float x, float y, const char* label, int amount, Color color) {
        c.text(x, y, 22, label, kDim);
        const std::string text = with_thousands(amount);
        const float size = std::min(38.0f, 38 * 172 / c.text_width(38, text, true));
        c.text(x, y + 44, size, text, color, Align::left, true);  // the score counts up all the time in Endless
    };
    value(kLeft, 578, "Score", v.score, kBright);
    value(kSecond, 578, "Best", v.best_score, kDim);
    value(kLeft, 682, "Kills", v.kills, kBright);
    value(kSecond, 682, "Credits", v.credits, kBright);
    draw_legend(c, s.map, kLeft, kBand + 83, 806, 22);
}

// ---------------------------------------------------------------- 540 x 360

constexpr float kStripH = 62, kFootY = 320;
constexpr MapArea kSmallMap{10, kStripH + 8, 520, kFootY - kStripH - 14};

void small_page(Canvas& c, const State& s, const MapOptions& o) {
    const SurvivalState& v = s.survival;
    // At least three digits wide, so that the line breaks stay the same on the way there.
    const std::string distance = v.active ? "" : distance_text(s.map);
    const float room = 512 - (distance.empty() ? 0.0f : std::max(c.text_width(21, distance), c.text_width(21, "888 m")) + 16);
    const auto lines = v.active ? std::vector<std::string>{} : c.wrap(20, s.objective, room, 2);
    const float extra = lines.size() > 1 ? 24.0f : 0.0f, foot = kFootY - extra;  // a second line comes off the map
    MapArea area = kSmallMap;
    area.h -= extra;
    if (has_map(s)) draw_map(c, s, o, area, 0.62f);
    else c.text(270, 196, 23, kNoMap, kDim, Align::center);
    c.rect(-1000, -1000, 2600, 1000 + kStripH, kBackground);
    c.rect(-1000, foot, 2600, 900, kBackground);
    c.rect(0, kStripH, 540, 1.2f, kLine);
    c.rect(0, foot, 540, 1.2f, kLine);
    if (has_map(s) && enemies_hidden(s, o)) c.text(526, foot - 8, 15, kEnemiesHidden, kDim, Align::right);

    const auto value = [&](float x, const std::string& text, const char* label, Color color, bool digits = false) {
        c.text(x, 35, 32, text, color, Align::left, digits);
        c.text(x, 54, 16, label, kDim);
    };
    value(14, number(s.health), "Health", number_color(s.health, s.health_max));
    value(100, std::to_string(s.stasis), "Stasis", s.stasis ? kBright : kAmber);
    stasis_line(c, 126, 31, 26, s);
    oxygen(c, s, 174, 35, 32, Align::left);
    c.text(174, 54, 16, "Oxygen", oxygen_label(s));
    if (v.active) value(270, clock_text(v.clock_ms), "Time", clock_color(v), true);
    if (s.current_weapon >= 0) {
        const WeaponState& w = s.weapons[std::size_t(s.current_weapon)];
        const std::string more = extra_text(w.reserve);
        extra_bar(c, 518, 10, 8, 44, w);
        c.text(508, 35, 21, more, extra_color(w), Align::right);
        c.text(500 - c.text_width(21, more), 35, 34, std::to_string(w.clip), clip_colors(w).number, Align::right);
        c.text(508, 54, 16, weapon_name(s), kDim, Align::right);
    }
    if (v.active) {
        c.text(14, 347, 19, "Wave " + std::to_string(v.wave), kText);
        c.text(160, 347, 19, "Combo " + std::to_string(v.combo), v.combo ? kText : kDim, Align::center);
        c.text(300, 347, 19, "Kills " + std::to_string(v.kills), kText, Align::center);
        c.text(526, 347, 19, "Score " + with_thousands(v.score), kText, Align::right);
        return;
    }
    c.text(526, 347 - extra * 0.5f, 21, distance, kAmber, Align::right);
    for (std::size_t i = 0; i < lines.size(); ++i) c.text(14, 347 - extra + float(i) * 24, 20, lines[i], kBright);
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

namespace {
float whole_level_scale(const State& s, bool small) {
    const MapArea& area = small ? kSmallMap : s.survival.active ? kSurvivalMap : kStoryMap;
    return fit_scale(*s.map.floor, area.w, area.h);
}
bool set_zoom(MapOptions& options, const State& s, int wanted) {
    int& level = options.zoom(s);
    if (wanted == level) return false;
    if (level > 0) options.close_zoom(s) = level;
    level = wanted;
    return true;
}
}  // namespace

bool zoom_map(MapOptions& options, const State& s, int step, bool small) {
    return has_map(s) && set_zoom(options, s, next_zoom(options.zoom(s), step, whole_level_scale(s, small)));
}

bool toggle_whole_level(MapOptions& options, const State& s, bool small) {
    return has_map(s) && set_zoom(options, s, other_zoom(options.zoom(s), options.close_zoom(s), whole_level_scale(s, small)));
}

void draw_page(Canvas& c, const State& s, const MapOptions& options, bool small) {
    c.begin(kBackground);
    const Vec size = small ? Vec{540, 360} : Vec{1600, 1000};
    const float u = std::min(c.width() / size.x, c.height() / size.y);
    c.set_view({(c.width() - size.x * u) * 0.5f, (c.height() - size.y * u) * 0.5f}, u);
    if (!s.playing) c.text(size.x * 0.5f, size.y * 0.52f, small ? 23 : 32, "Load a game to see the map", kDim, Align::center);
    else if (small) small_page(c, s, options);
    else if (s.survival.active) survival_wide(c, s, options);
    else story_wide(c, s, options);
    if (!small) {
        c.set_view({}, 1.0f);
        window_frame(c, c.width(), c.height(), u);
    }
    c.end();
}

}  // namespace companion
