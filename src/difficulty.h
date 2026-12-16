// Named representation and string mappings for the native SaveGame::Difficulty enum.
//
// In libDeadSpace.so (SaveGame::getDifficulty / SaveGame::getDifficultyString),
// the underlying integer values are non-monotonic:
//   -1 -> "NONE"
//    0 -> "NORMAL"     (UI: "Medium")
//    1 -> "HARD"       (UI: "Hard")
//    2 -> "SOFT"       (UI: "Easy")
//    3 -> "DIFF_NIGHT" (UI: "Nightmare")
#pragma once

#include <cstdint>
#include <string_view>

namespace game {

enum class Difficulty : int {
    None = -1,
    Normal = 0,
    Hard = 1,
    Easy = 2,
    Nightmare = 3,
};

// Number of playable difficulty slots indexed 0..3 in native arrays (e.g. AchievementData levelCompletes).
constexpr std::uint32_t kDifficultyCount = 4;

constexpr bool is_valid_difficulty(int raw) {
    return raw >= 0 && static_cast<std::uint32_t>(raw) < kDifficultyCount;
}

constexpr Difficulty difficulty_from_int(int raw) {
    switch (raw) {
        case static_cast<int>(Difficulty::Normal): return Difficulty::Normal;
        case static_cast<int>(Difficulty::Hard): return Difficulty::Hard;
        case static_cast<int>(Difficulty::Easy): return Difficulty::Easy;
        case static_cast<int>(Difficulty::Nightmare): return Difficulty::Nightmare;
        default: return Difficulty::None;
    }
}

constexpr std::uint32_t difficulty_index(Difficulty difficulty) {
    return static_cast<std::uint32_t>(static_cast<int>(difficulty));
}

// Human-readable UI label.
constexpr std::string_view difficulty_label(Difficulty difficulty) {
    switch (difficulty) {
        case Difficulty::Easy: return "Easy";
        case Difficulty::Normal: return "Medium";
        case Difficulty::Hard: return "Hard";
        case Difficulty::Nightmare: return "Nightmare";
        case Difficulty::None: return "None";
    }
    return "Unknown";
}

// SaveGame::getDifficultyString / misc.difficulty SBIN string value.
constexpr std::string_view difficulty_save_string(Difficulty difficulty) {
    switch (difficulty) {
        case Difficulty::Easy: return "SOFT";
        case Difficulty::Normal: return "NORMAL";
        case Difficulty::Hard: return "HARD";
        case Difficulty::Nightmare: return "DIFF_NIGHT";
        case Difficulty::None: return "NONE";
    }
    return "UNKNOWN";
}

// TextManager string ID in published/stringdata/*/deadspace.bin.
constexpr std::string_view difficulty_string_id(Difficulty difficulty) {
    switch (difficulty) {
        case Difficulty::Easy: return "EASY";
        case Difficulty::Normal: return "NORMAL";
        case Difficulty::Hard: return "HARD";
        case Difficulty::Nightmare: return "DIFF_NIGHT";
        case Difficulty::None: return "";
    }
    return "";
}

constexpr Difficulty difficulty_from_save_string(std::string_view save_str) {
    if (save_str == "SOFT") return Difficulty::Easy;
    if (save_str == "NORMAL") return Difficulty::Normal;
    if (save_str == "HARD") return Difficulty::Hard;
    if (save_str == "DIFF_NIGHT") return Difficulty::Nightmare;
    return Difficulty::None;
}

}  // namespace game
