#include "companion_pages.h"

#include <algorithm>
#include <cmath>

#include "survival_mode_core.h"

namespace companion {
namespace {

constexpr Color kBackground{4, 11, 16}, kPanel{11, 30, 41}, kEmpty{20, 50, 64}, kLine{44, 102, 127}, kDim{104, 158, 180},
    kText{169, 228, 251}, kBright{238, 250, 255}, kBlue{53, 200, 245}, kAmber{255, 184, 77}, kRed{255, 91, 71},
    kInk{4, 20, 28};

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

// Stasis as the crescent beside the spine, one segment for each charge.
void stasis_gauge(Canvas& c, Vec center, float radius, float width, float number_size, const State& state) {
    constexpr float kFrom = 155, kSweep = 230;
    const int n = std::max(1, state.stasis_max);
    const float each = kSweep / float(n), gap = n > 1 ? 3.0f : 0.0f;
    for (int i = 0; i < n; ++i) {
        const float a = kFrom + each * float(i);
        c.arc(center, radius, width, a + gap, a + each - gap, i < state.stasis ? kText : kEmpty);
    }
    c.text(center.x, center.y + number_size * 0.36f, number_size, std::to_string(state.stasis),
           state.stasis ? kBright : kAmber, Align::center);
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
    }
    small_weapon(c, s, 474, 211);
    c.text(474, 309, 42, std::to_string(v.kills), kBright, Align::center);
    c.text(474, 335, 20, "Kills", kDim, Align::center);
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

std::array<Box, kPages.size()> draw_page(Canvas& c, const State& s, Page page, bool small) {
    c.begin(kBackground);
    const Vec size = small ? Vec{540, 360} : Vec{1600, 1000};
    const float u = std::min(c.width() / size.x, c.height() / size.y);
    if (!small) window_frame(c, c.width(), c.height(), u);
    c.set_view({(c.width() - size.x * u) * 0.5f, (c.height() - size.y * u) * 0.5f}, u);

    std::array<Box, kPages.size()> tabs;
    const char* const names[] = {"Map", "Stats"};
    for (std::size_t i = 0; i < kPages.size(); ++i) {
        const float w = small ? 270.0f : 170.0f, h = small ? 54.0f : 64.0f;
        const float x = small ? float(i) * w : 56 + float(i) * (w + 14), y = small ? 0.0f : 44.0f, cut = small ? 0.0f : 18.0f;
        const bool on = kPages[i] == page;
        c.polygon({{x, y}, {x + w - cut, y}, {x + w, y + cut}, {x + w, y + h}, {x + cut, y + h}, {x, y + h - cut}}, on ? kText : kPanel);
        c.text(x + w * 0.5f, y + h * 0.5f + 9.5f, small ? 25 : 27, names[i], on ? kInk : kDim, Align::center);
        const Vec at = c.to_window({x, y});
        tabs[i] = {at.x, at.y, w * u, h * u};
    }

    const auto note = [&](const char* text) { c.text(size.x * 0.5f, size.y * 0.54f, small ? 23 : 32, text, kDim, Align::center); };
    if (page == Page::map) {
        note("The map is not ready yet");
    } else if (!s.playing) {
        note("Load a game to see your stats");
    } else if (s.survival.active) {
        (small ? survival_small : survival_wide)(c, s);
    } else {
        (small ? story_small : story_wide)(c, s);
    }
    if (!small && s.playing) {
        const auto& v = s.survival;
        const std::string bright = v.active ? v.arena : s.title;
        const std::string dim = v.active ? "Wave " + std::to_string(v.wave) + "    " + (v.timed ? "5 Minutes to Kill" : "Endless") : s.chapter;
        const float w = c.text_width(25, bright);
        c.text(1544, 85, 25, bright, kBright, Align::right);
        c.text(1544 - w - 34, 85, 25, dim, kDim, Align::right);
    }
    c.end();
    return tabs;
}

}  // namespace companion
