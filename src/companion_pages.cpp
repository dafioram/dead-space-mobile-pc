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

// The part of the map that nothing covers: between the columns, or for a whole level that is much wider than tall,
// between the objective and the weapons.
MapArea map_area(const State& s, int zoom, const Page& page) {
    if (page.small) return {126, 6, page.width - 132, page.height - (s.survival.active ? 68.0f : 54.0f)};
    if (s.survival.active) return {402, 54, page.width - 402 - 218, page.height - 108};
    const MapArea tall{360, 54, page.width - 360 - 238, page.height - 108}, wide{56, 340, page.width - 56 - 218, page.height - 340 - 320};
    const auto scale = [&](const MapArea& area) { return fit_scale(*s.map.floor, area.w, area.h); };
    return zoom == 0 && scale(wide) > scale(tall) ? wide : tall;
}

// What lies behind text is dimmed. The map itself fills the window.
void shade(Canvas& c, float x, float y, float w, float h) { c.rect(x, y, w, h, kBackground.faded(0.80f)); }
// The size at which a text is no wider than `room`.
float fitting(Canvas& c, float size, const std::string& text, float room, bool digits = false) {
    return size * std::min(1.0f, room / std::max(1.0f, c.text_width(size, text, digits)));
}

// ---------------------------------------------------------------- the large page

constexpr float kLeft = 64;          // the left column's text
constexpr float kStoryLeftW = 264, kSurvivalLeftW = 306;
constexpr float kRailInset = 128;    // the middle of the right column, from the right edge
constexpr float kAmountInset = 70;   // Credits and Power Nodes end here

void body(Canvas& c, const State& s, float x) {
    shade(c, x - 82, 40, 164, s.oxygen_station_m >= 0 ? 666.0f : 642.0f);
    spine(c, x, 64, 0.50f, s.health, s.health_max);
    c.text(x, 424, 48, number(s.health), number_color(s.health, s.health_max), Align::center);
    c.text(x, 452, 20, "Health", kDim, Align::center);
    if (s.stasis_max > 0) {
        stasis_gauge(c, {x, 520}, 38, 9, 36, s);
        c.text(x, 580, 20, "Stasis", kDim, Align::center);
    }
    oxygen(c, s, x, 640, 40, Align::center);
    c.text(x, 668, 20, "Oxygen", oxygen_label(s), Align::center);
    if (s.oxygen_station_m >= 0) {
        c.text(x, 695, 19, "Station " + std::to_string(int(std::lround(s.oxygen_station_m))) + " m", kText, Align::center);
    }
}

// The weapon in hand, and below it all the ammo of each of the others. It ends at the bottom of the page.
void weapons(Canvas& c, const State& s, float bottom, float shaded_w) {
    constexpr float kRow = 31, kInHand = 128;
    int others = 0;
    for (std::size_t i = 0; i < s.weapons.size(); ++i) others += s.weapons[i].owned && int(i) != s.current_weapon;
    const float rows = others ? 16 + kRow * float(others) : 0, right = kLeft + kStoryLeftW;
    float y = bottom - 50 - rows - (s.current_weapon >= 0 ? kInHand : 0);
    shade(c, kLeft - 24, y - 10, shaded_w, bottom - 40 - (y - 10));
    if (s.current_weapon >= 0) {
        const WeaponState& w = s.weapons[std::size_t(s.current_weapon)];
        c.text(kLeft, y + 24, 25, weapon_name(s), kText);
        c.text(kLeft - 2, y + 88, 64, std::to_string(w.clip), clip_colors(w).number);
        c.text(right - 26, y + 86, 32, extra_text(w.reserve), extra_color(w), Align::right);
        extra_bar(c, right - 12, y + 32, 12, 58, w);
        clip_bar(c, kLeft, y + 106, kStoryLeftW, 22, w);
        y += kInHand;
    }
    y += 38;
    for (std::size_t i = 0; i < s.weapons.size(); ++i) {
        const WeaponState& w = s.weapons[i];
        if (!w.owned || int(i) == s.current_weapon) continue;
        const Level level = ammo_level(w);
        c.text(kLeft, y, 22, kWeaponNames[i], kDim);
        c.text(right, y, 22, with_thousands(w.clip + w.reserve), level == Level::good ? kText : level_color(level), Align::right);
        y += kRow;
    }
}

void story_large(Canvas& c, const State& s, const MapOptions& o, const Page& page) {
    const float right = page.width - kAmountInset;
    if (has_map(s)) draw_map(c, s, o, map_area(s, o.zoom(s), page), 1.0f);
    else c.text(page.width * 0.5f, page.height * 0.5f, 32, kNoMap, kDim, Align::center);

    // Four lines are enough for the longest objective in any of the game's languages.
    const auto lines = c.wrap(27, s.objective, kStoryLeftW, 4);
    const std::string distance = distance_text(s.map);
    shade(c, kLeft - 24, 40, kStoryLeftW + 48, 100 + float(lines.size()) * 35 + (distance.empty() ? 0.0f : 44.0f));
    c.text(kLeft, 82, 23, s.chapter, kDim);
    c.text(kLeft, 114, fitting(c, 27, s.title, kStoryLeftW), s.title, kBright);
    float y = 164;
    for (const std::string& line : lines) c.text(kLeft, y, 27, line, kBright), y += 35;
    c.text(kLeft, y + 8, 32, distance, kAmber);

    weapons(c, s, page.height, kStoryLeftW + 48);
    body(c, s, page.width - kRailInset);

    const bool hidden = has_map(s) && enemies_hidden(s, o);
    shade(c, right - 168, page.height - (hidden ? 214.0f : 160.0f), 192, hidden ? 174.0f : 120.0f);
    if (hidden) c.text(right, page.height - 188, 19, kEnemiesHidden, kDim, Align::right);
    const auto amount = [&](float up, int value, const char* label) {
        c.text(right, page.height - up, 27, with_thousands(value), kBright, Align::right);
        c.text(right, page.height - up + 22, 18, label, kDim, Align::right);
    };
    amount(126, s.credits, "Credits");
    amount(70, s.nodes, "Power Nodes");
}

void survival_large(Canvas& c, const State& s, const MapOptions& o, const Page& page) {
    const SurvivalState& v = s.survival;
    constexpr float kWidth = kSurvivalLeftW, kSecond = kLeft + 176;
    if (has_map(s)) draw_map(c, s, o, map_area(s, o.zoom(s), page), 1.0f);
    else c.text(page.width * 0.5f + 90, page.height * 0.5f, 32, kNoMap, kDim, Align::center);

    shade(c, kLeft - 24, 40, kWidth + 48, 588);
    c.text(kLeft, 82, 23, v.timed ? "5 Minutes to Kill" : "Endless", kDim);
    c.text(kLeft + kWidth, 82, 23, "Wave " + std::to_string(v.wave), kText, Align::right);
    c.text(kLeft, 114, 27, v.arena, kBright);
    const std::string clock = clock_text(v.clock_ms), combo = std::to_string(v.combo), bonus = bonus_text(v);
    c.text(kLeft - 5, 212, fitting(c, 104, clock, kWidth, true), clock, clock_color(v), Align::left, true);
    c.text(kLeft - 4, 312, 78, combo, v.combo ? kBright : kEmpty, Align::left, true);
    c.text(kLeft + 12 + c.text_width(78, combo, true), 310, 26, "hit combo", v.combo ? kBright : kDim);
    c.rect(kLeft, 332, kWidth, 5, kEmpty);  // time left to land the next hit
    c.rect(kLeft, 332, kWidth * std::clamp(float(v.combo_ms) / float(std::max(1, v.combo_window_ms)), 0.0f, 1.0f), 5, kBright);
    combo_bar(c, kLeft, 356, kWidth, 18, v);
    c.text(kLeft, 412, fitting(c, 22, bonus, kWidth), bonus, v.combo ? kText : kDim);
    const auto value = [&](float x, float y, const char* label, int amount, Color color) {
        const std::string text = with_thousands(amount);
        c.text(x, y, 20, label, kDim);
        // The score counts up all the time in Endless.
        c.text(x, y + 38, fitting(c, 34, text, x == kLeft ? 154.0f : kLeft + kWidth - kSecond, true), text, color, Align::left, true);
    };
    value(kLeft, 478, "Score", v.score, kBright);
    value(kSecond, 478, "Best", v.best_score, kDim);
    value(kLeft, 564, "Kills", v.kills, kBright);
    value(kSecond, 564, "Credits", v.credits, kBright);

    weapons(c, s, page.height, kWidth + 48);
    const float x = page.width - kRailInset;
    body(c, s, x);
    shade(c, x - 82, page.height - 270, 164, 230);
    draw_legend(c, s.map, x - 60, page.height - 236, 20, 34);
}

// ---------------------------------------------------------------- the small page

constexpr float kSmallLeftW = 118;
// How much of the bottom the objective takes, or the numbers of Survival.
constexpr float kFootStory = 40, kFootSurvival = 56, kFootLine = 24;

void small_page(Canvas& c, const State& s, const MapOptions& o, const Page& page) {
    const SurvivalState& v = s.survival;
    const float w = page.width, right = w - 14;
    // At least three digits wide, so that the line breaks stay the same on the way there.
    const std::string distance = v.active ? "" : distance_text(s.map);
    const float room = w - 28 - (distance.empty() ? 0.0f : std::max(c.text_width(21, distance), c.text_width(21, "888 m")) + 16);
    const auto lines = v.active ? std::vector<std::string>{} : c.wrap(20, s.objective, room, 2);
    const float extra = lines.size() > 1 ? kFootLine : 0.0f;  // a second line comes off the map
    const float foot = page.height - (v.active ? kFootSurvival : kFootStory) - extra;
    MapArea area = map_area(s, o.zoom(s), page);
    area.h -= extra;
    if (has_map(s)) draw_map(c, s, o, area, 0.62f);
    else c.text(area.x + area.w * 0.5f, foot * 0.5f, 21, kNoMap, kDim, Align::center);
    shade(c, 0, 0, kSmallLeftW, foot);
    c.rect(0, foot, w, page.height - foot, kBackground);
    c.rect(0, foot, w, 1.2f, kLine);
    if (has_map(s) && enemies_hidden(s, o)) c.text(right, foot - 8, 15, kEnemiesHidden, kDim, Align::right);

    c.text(12, 38, 32, number(s.health), number_color(s.health, s.health_max));
    c.text(12, 57, 16, "Health", kDim);
    c.text(12, 100, 32, std::to_string(s.stasis), s.stasis ? kBright : kAmber);
    stasis_line(c, 40, 96, 40, s);
    c.text(12, 119, 16, "Stasis", kDim);
    oxygen(c, s, 12, 162, 32, Align::left);
    c.text(12, 181, 16, "Oxygen", oxygen_label(s));
    if (s.current_weapon >= 0) {
        const WeaponState& weapon = s.weapons[std::size_t(s.current_weapon)];
        const std::string clip = std::to_string(weapon.clip), more = extra_text(weapon.reserve);
        const float after = 18 + c.text_width(36, clip);
        c.text(12, foot - 38, 36, clip, clip_colors(weapon).number);
        c.text(after, foot - 38, fitting(c, 21, more, 94 - after), more, extra_color(weapon));
        extra_bar(c, 100, foot - 66, 7, 44, weapon);
        c.text(12, foot - 18, fitting(c, 15, weapon_name(s), 82), weapon_name(s), kDim);
    }
    if (v.active) {
        const float step = (w - 28) * 0.2f;
        const auto value = [&](float x, const std::string& text, const char* label, Color color, Align align = Align::left) {
            c.text(x, page.height - 26, fitting(c, 26, text, step * (align == Align::right ? 1.25f : 0.9f), true), text, color, align, true);
            c.text(x, page.height - 9, 15, label, kDim, align);
        };
        value(12, clock_text(v.clock_ms), "Time", clock_color(v));
        value(12 + step, std::to_string(v.wave), "Wave", kText);
        value(12 + step * 2, std::to_string(v.combo), "Combo", v.combo ? kBright : kDim);
        value(12 + step * 3, std::to_string(v.kills), "Kills", kText);
        value(right, with_thousands(v.score), "Score", kText, Align::right);
        return;
    }
    c.text(right, page.height - 13 - extra * 0.5f, 21, distance, kAmber, Align::right);
    for (std::size_t i = 0; i < lines.size(); ++i) c.text(12, page.height - 13 - extra + float(i) * kFootLine, 20, lines[i], kBright);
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
float whole_level_scale(const State& s, const Page& page) {
    const MapArea area = map_area(s, 0, page);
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

bool zoom_map(MapOptions& options, const State& s, int step, const Page& page) {
    return has_map(s) && set_zoom(options, s, next_zoom(options.zoom(s), step, whole_level_scale(s, page)));
}

bool toggle_whole_level(MapOptions& options, const State& s, const Page& page) {
    return has_map(s) && set_zoom(options, s, other_zoom(options.zoom(s), options.close_zoom(s), whole_level_scale(s, page)));
}

void draw_page(Canvas& c, const State& s, const MapOptions& options, const Page& page) {
    c.begin(kBackground);
    const float u = c.width() / page.width;
    c.set_view({}, u);
    if (!s.playing) c.text(page.width * 0.5f, page.height * 0.52f, page.small ? 23 : 32, "Load a game to see the map", kDim, Align::center);
    else if (page.small) small_page(c, s, options, page);
    else if (s.survival.active) survival_large(c, s, options, page);
    else story_large(c, s, options, page);
    if (!page.small) {
        c.set_view({}, 1.0f);
        window_frame(c, c.width(), c.height(), u);
    }
    c.end();
}

}  // namespace companion
