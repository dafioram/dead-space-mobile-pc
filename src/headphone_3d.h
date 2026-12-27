// Direction for headphones: makes a sound with a position seem to come from there instead of from between the ears.
//
// A sound from the side reaches the far ear later, a little quieter and duller (the head is in the way); one from behind
// is duller in both ears (the outer ear faces forward). A sound straight ahead is left as it is.
//
// The numbers for the side are typical of measurements on heads. Real ears dull a sound from behind mostly above 2 kHz,
// but the growls of the game's monsters have almost everything below 1 kHz, so here it starts much lower.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace headphone_3d {

// Vandal's own sounds: grunts, stomps, the menus and the weapon in hand. The player is Vandal, so these keep the stereo
// panning, although Vandal stands left of the camera's middle. What has left the hand (blade, mine, a Stasis hit) is not
// one of them.
inline bool own_sound(std::string_view event) {
    if (event.starts_with("deadspace/line_gun/line_gun_mine")) return false;
    for (const std::string_view own : {"deadspace/player/", "deadspace/ui/", "deadspace/plasma_cutter/", "deadspace/plasma_saw/",
                                       "deadspace/ripper/", "deadspace/line_gun/", "deadspace/corer/"})
        if (event.starts_with(own)) return true;
    return event == "deadspace/stasis/stasis";
}

struct Direction {
    float side = 0.0f;   // -1 left, 1 right
    float front = 1.0f;  // 1 ahead, -1 behind; both 0 is straight above or below
};

// Of a sound at `r` relative to a listener who looks along `f` (y is up). Only the direction in which the listener
// faces counts, not looking up or down. Close to the listener it fades out: the direction there jumps about.
inline Direction direction(float fx, float fz, float rx, float ry, float rz) {
    const float flat = std::sqrt(rx * rx + rz * rz), distance = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (fx * fx + fz * fz < 1e-8f || distance < 1e-4f) return {};
    if (flat < 1e-4f) return distance < 0.3f ? Direction{} : Direction{0.0f, 0.0f};
    const float angle = std::atan2(fx, fz) - std::atan2(rx, rz);  // as for the stereo panning: right is positive
    const float t = std::clamp((distance - 0.3f) / 0.9f, 0.0f, 1.0f), known = t * t * (3.0f - 2.0f * t);
    const float level = flat / distance;
    return {std::sin(angle) * level * known, 1.0f + (std::cos(angle) * level - 1.0f) * known};
}

inline float from_db(float db) { return std::pow(10.0f, db / 20.0f); }

struct Ear {
    float delay = 0.0f;   // seconds
    float level = 1.0f;
    float treble = 1.0f;  // level above kHeadShadowHz
};
struct Ears {
    Ear left, right;
    float back = 1.0f;  // level above kBackHz, in both ears
};

inline constexpr float kHeadShadowHz = 1500.0f, kBackHz = 500.0f;
inline constexpr float kHeadRadius = 0.0875f, kSpeedOfSound = 343.0f;
inline constexpr float kFarTrebleDb = -14.0f, kFarLevelDb = -4.0f, kNearTrebleDb = 2.0f, kBackDb = -14.0f;
inline constexpr float kMaxDelay = kHeadRadius / kSpeedOfSound * 2.5708f;  // straight from the side: 0.66 ms

inline Ears ears(const Direction& d) {
    const float side = std::clamp(d.side, -1.0f, 1.0f), away = std::fabs(side);
    Ear facing, hidden;
    facing.treble = from_db(kNearTrebleDb * away);
    hidden.delay = kHeadRadius / kSpeedOfSound * (std::asin(away) + away);  // the way around a round head
    hidden.level = from_db(kFarLevelDb * away);
    hidden.treble = from_db(kFarTrebleDb * away);
    return {side > 0.0f ? hidden : facing, side > 0.0f ? facing : hidden, from_db(kBackDb * std::clamp(-d.front, 0.0f, 1.0f))};
}

// Changes only what is above a frequency.
struct Shelf {
    float low = 0.0f;
    float operator()(float x, float follow, float treble) {
        low += follow * (x - low);
        return low + treble * (x - low);
    }
};
inline float shelf_follow(float hz, float rate) { return 1.0f - std::exp(-6.2831853f * hz / rate); }

// Filter settings for one output rate.
struct Rate {
    float hz = 0.0f, shadow = 0.0f, back = 0.0f, glide = 0.0f;
    explicit Rate(float rate)
        : hz(rate), shadow(shelf_follow(kHeadShadowHz, rate)), back(shelf_follow(kBackHz, rate)),
          glide(1.0f - std::exp(-1.0f / (0.015f * rate))) {}  // a moving sound follows in about 15 ms, without clicks
};

// One sound.
class Voice {
public:
    void aim(const Ears& to) { target_ = to; }
    void jump() { now_ = target_; }

    void process(float sample, const Rate& rate, float& left, float& right) {
        glide(now_.left, target_.left, rate.glide);
        glide(now_.right, target_.right, rate.glide);
        now_.back += rate.glide * (target_.back - now_.back);
        at_ = (at_ + 1) % line_.size();
        line_[at_] = back_(sample, rate.back, now_.back);
        left = now_.left.level * shadow_left_(delayed(now_.left.delay * rate.hz), rate.shadow, now_.left.treble);
        right = now_.right.level * shadow_right_(delayed(now_.right.delay * rate.hz), rate.shadow, now_.right.treble);
    }

private:
    static void glide(Ear& now, const Ear& to, float step) {
        now.delay += step * (to.delay - now.delay);
        now.level += step * (to.level - now.level);
        now.treble += step * (to.treble - now.treble);
    }
    float delayed(float samples) const {
        const float s = std::clamp(samples, 0.0f, float(line_.size() - 2));
        const std::size_t whole = std::size_t(s);
        const float a = line_[(at_ + line_.size() - whole) % line_.size()], b = line_[(at_ + line_.size() - whole - 1) % line_.size()];
        return a + (b - a) * (s - float(whole));
    }

    std::array<float, 256> line_{};  // kMaxDelay at 192 kHz is 127 samples
    std::size_t at_ = 0;
    Shelf back_, shadow_left_, shadow_right_;
    Ears now_, target_;
};

}  // namespace headphone_3d
