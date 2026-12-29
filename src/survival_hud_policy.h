// What Survival's display shows and when, with the values of the iPad game (HudCombo, HudTime, HudComboCredits,
// FloatingText, GameModeSurvival and Tweaks in version 1.3.11). Drawing is in survival_hud.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "survival_mode_core.h"

namespace survival_hud {

using survival_core::EnemyKind;
using Combo = survival_core::Scheduler;

// 0xAARRGGBB
inline constexpr std::uint32_t kCyan = 0xff6ee1e1u, kGreen = 0xff00ff00u, kYellow = 0xfffcff00u, kOrange = 0xffff9000u,
                               kRed = 0xffff0000u, kWhite = 0xffffffffu, kGrey = 0xff909090u;

inline constexpr int kBonusShownMs = 2500;   // Credits and added time
inline constexpr int kAnimationMs = 500;     // of the combo number
inline constexpr int kLowTimeMs = 20000;     // the clock of 5 Minutes to Kill blinks below this
inline constexpr int kBlinkMs = 1000, kBlinkHiddenMs = 300;
inline constexpr int kFloatMs = 1000, kFloatDelayMs = 300;
inline constexpr float kFloatRisePerMs = 0.04f;

// The combo levels, 0 to 4, or -1 before the first.
constexpr int level_at(int hits) {
    for (std::size_t i = 0; i < Combo::kComboLevels.size(); ++i) {
        if (hits == Combo::kComboLevels[i].hits) return int(i);
    }
    return -1;
}
constexpr int kMostHits = Combo::kComboLevels.back().hits;

constexpr std::uint32_t mix(std::uint32_t a, std::uint32_t b, float part_of_a) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float v = float(a >> shift & 0xffu) * part_of_a + float(b >> shift & 0xffu) * (1.0f - part_of_a);
        out |= std::uint32_t(v) << shift;
    }
    return out;
}

// `pulse` is Animation::value(). From the last level on, the color goes to and fro between white and grey.
constexpr std::uint32_t combo_color(int hits, float pulse) {
    constexpr std::array<std::uint32_t, 5> kColors{kCyan, kGreen, kYellow, kOrange, kRed};
    for (std::size_t i = 0; i < kColors.size(); ++i) {
        if (hits < Combo::kComboLevels[i].hits) return kColors[i];
    }
    return mix(kWhite, kGrey, pulse);
}

struct Style {
    int size;
    std::uint32_t color;
};
// Of the "+hp" for a combo level in Endless
constexpr Style health_style(int level) {
    constexpr std::array<Style, 5> kStyles{{{16, kCyan}, {18, kGreen}, {20, kYellow}, {22, kOrange}, {24, kRed}}};
    return kStyles[std::size_t(std::clamp(level, 0, 4))];
}
constexpr std::uint32_t credits_color(int level) {
    constexpr std::array<std::uint32_t, 5> kColors{kGreen, kYellow, kOrange, kRed, kWhite};
    return kColors[std::size_t(std::clamp(level, 0, 4))];
}
// Of the added seconds in 5 Minutes to Kill, by the enemy that they are for
constexpr Style time_style(EnemyKind kind) {
    switch (kind) {
    case EnemyKind::Brute:
    case EnemyKind::UberBrute:
        return {24, kRed};
    case EnemyKind::Exploder:
    case EnemyKind::UberExploder:
        return {16, kGreen};
    case EnemyKind::Lurker:
    case EnemyKind::UberLurker:
        return {18, kYellow};
    case EnemyKind::Pregnant:
    case EnemyKind::UberPregnant:
        return {20, kOrange};
    default:
        return {14, kCyan};
    }
}

// "+5", or "+0.5" if it is not a whole number of seconds
inline std::string seconds_text(int ms) {
    char text[24];
    if (ms % 1000 == 0) std::snprintf(text, sizeof text, "+%d", ms / 1000);
    else std::snprintf(text, sizeof text, "+%.1f", double(ms) / 1000.0);
    return text;
}

inline constexpr bool clock_visible(bool timed, std::uint64_t clock_ms, std::uint32_t now_ms) {
    return !timed || clock_ms >= std::uint64_t(kLowTimeMs) || now_ms % kBlinkMs >= std::uint32_t(kBlinkHiddenMs);
}

struct Point {
    float x = 0, y = 0, z = 0;
    bool operator==(const Point&) const = default;
};
struct Float {
    std::string text;
    Style style{};
    Point at;
    int delay_ms = 0, left_ms = kFloatMs;
    float rise = 0;  // upwards from `at`, in layout units
    bool visible() const { return delay_ms <= 0; }
};

class Display {
public:
    void reset() { *this = {}; }

    // After a hit that counted
    void hit(int combo) {
        if (combo >= kMostHits) {
            if (!(running_ && looping_)) start(true);
        } else {
            looping_ = false;
            if (level_at(combo) >= 0) start(false);
        }
    }
    void credits_added(int amount, std::uint32_t color) {
        if (amount <= 0) return;
        credits_ = amount;
        credits_color_ = color;
        credits_ms_ = kBonusShownMs;
    }
    void time_added(int ms) {
        if (ms <= 0) return;
        time_ = time_ms_ > 0 ? time_ + ms : ms;  // what comes while the last one still shows is added to it
        time_ms_ = kBonusShownMs;
    }
    // A second text at the same place waits, so that both can be read.
    void add_float(std::string text, Style style, Point at) {
        Float f{std::move(text), style, at};
        if (has_last_ && at == last_) f.delay_ms = kFloatDelayMs;
        floats_.push_back(std::move(f));
        last_ = at;
        has_last_ = true;
    }

    // Only while the game runs. `combo` is what is left of it after this time.
    void tick(int ms, int combo) {
        if (ms <= 0) return;
        credits_ms_ = std::max(0, credits_ms_ - ms);
        time_ms_ = std::max(0, time_ms_ - ms);
        if (combo <= 0) running_ = looping_ = false;
        if (running_) {
            animation_ms_ += ms;
            if (animation_ms_ > kAnimationMs) {
                if (looping_) animation_ms_ %= kAnimationMs;
                else running_ = false;
            }
        }
        for (Float& f : floats_) {
            int passed = ms;
            if (f.delay_ms > 0) {
                f.delay_ms -= ms;
                if (f.delay_ms > 0) continue;
                passed = -f.delay_ms;
                f.delay_ms = 0;
            }
            f.left_ms -= passed;
            f.rise += kFloatRisePerMs * float(passed);
        }
        std::erase_if(floats_, [](const Float& f) { return f.left_ms <= 0; });
    }

    // 0 to 1: three quick beats when a level is reached, one slow beat after another from the last level on
    float pulse() const {
        if (!running_) return 0.0f;
        if (!pulsing_) {
            constexpr int kBeat = kAnimationMs / 3;
            return std::sin(float(animation_ms_ % kBeat) / float(kBeat) * 3.14159265f);
        }
        const float part = float(animation_ms_) / float(kAnimationMs), t = std::clamp(part <= 0.5f ? part * 2 : 2 - part * 2, 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    }
    int credits() const { return credits_ms_ > 0 ? credits_ : 0; }
    std::uint32_t credits_color() const { return credits_color_; }
    int time() const { return time_ms_ > 0 ? time_ : 0; }
    const std::vector<Float>& floats() const { return floats_; }

private:
    void start(bool pulsing) {
        running_ = true;
        looping_ = pulsing_ = pulsing;
        animation_ms_ = 0;
    }

    bool running_ = false, looping_ = false, pulsing_ = false;
    int animation_ms_ = 0;
    int credits_ = 0, credits_ms_ = 0;
    std::uint32_t credits_color_ = kWhite;
    int time_ = 0, time_ms_ = 0;
    std::vector<Float> floats_;
    Point last_;
    bool has_last_ = false;
};

struct ComboLook {
    float number_scale, bar_scale, alpha;
};
inline ComboLook combo_look(int hits, float pulse) {
    if (hits >= kMostHits) return {1 + 0.5f * pulse, 1, 1};
    return {1 + 0.75f * pulse, 1 + 0.75f * pulse, 1 - 0.25f * pulse};
}

}  // namespace survival_hud
