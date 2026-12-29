// The iPad game's sounds for Survival. The Android game does not have them; they are played from the imported iPad files
// (published/sounds/*.fsb), so only with the port's own audio player.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "survival_mode_core.h"

namespace survival_sounds {

enum class Sound { credits, time, health, combo_lost, combo_max };

// When they play, from GameModeSurvival, HudTime and HudComboCredits (version 1.3.11)
inline std::vector<Sound> for_hit(int combo, bool timed, bool heals) {
    const auto& levels = survival_core::Scheduler::kComboLevels;
    for (const auto& level : levels) {
        if (combo != level.hits) continue;
        std::vector<Sound> out;
        if (timed) out.push_back(Sound::time);
        else if (heals) out.push_back(Sound::health);
        out.push_back(Sound::credits);
        if (combo == levels.back().hits) out.push_back(Sound::combo_max);
        return out;
    }
    return {};
}
constexpr bool is_loss(int combo_before, int combo_now) {
    return combo_now == 0 && combo_before >= survival_core::Scheduler::kComboLevels.front().hits;
}
constexpr bool alarm_wanted(bool timed, std::uint64_t clock_ms) { return timed && clock_ms > 0 && clock_ms <= 20000; }

void init(const std::string& ipad_files);  // its folder, or "" for none
void play(Sound sound);
// Each goes on until it is switched off. To be called again in every frame is fine.
void alarm(bool on);     // the last 20 seconds of 5 Minutes to Kill
void counting(bool on);  // the results page
void stop();             // both

}  // namespace survival_sounds
