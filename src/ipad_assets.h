// Files that only the iPad version has, for the game to open as if they were its own.
//
// <game-dir>/ios_assets/ (staged by --ipa) holds the iPad's whole data. The game must not get a file of it by accident:
// only those listed here are served, by their name in the Android assets.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ipad_assets {

// The Heavy Pulse Rifle: Android has its icons and texts, but not these. An Android file of the same name wins.
inline constexpr std::array<std::string_view, 9> kIpadOnly = {
    "published/models/burst_rifle.bin",
    "published/models/burst_rifle.m3g",
    "published/textures/texture_burst_rifle.m3g",
    "published/textures/texture_burst_rifle_muzzle_flare.m3g",
    "published/textures/texture_burst_rifle_vent_flame.m3g",
    "published/textures/texture_fx_projectile_burst_rifle.m3g",
    "published/textures_uncompressed/texture_burst_rifle_heat_gauge.m3g",
    "published/textures_uncompressed/texture_burst_rifle_heat_gauge_bg.m3g",
    "published/textures_uncompressed/texture_burst_rifle_heat_gauge_fg.m3g",
};

// The player's model with the rifle's four animations. These replace Android files, and only when asked for.
inline constexpr std::array<std::string_view, 2> kPlayerModel = {
    "published/models/isaac.bin",
    "published/models/isaac.m3g",
};

// Which file on disk the game gets for `name` ("published/..."); nothing if Android's own is to be used.
class Overlay {
public:
    Overlay() = default;
    Overlay(std::string android_assets, std::string ios_assets, bool player_model);
    std::optional<std::string> find(std::string_view name) const;
    // Adds what is served from `folder` ("published/textures") to a listing of it: the game only opens files it has seen there.
    void add_to_listing(std::string_view folder, std::vector<std::string>& names) const;
    int ipad_only_files() const { return count_; }
    bool player_model() const { return player_model_; }

private:
    std::string ios_;
    std::array<bool, kIpadOnly.size()> served_{};
    int count_ = 0;
    bool player_model_ = false;
};

void set_player_model_requested(bool on);  // --ipad-player-model
void init(const std::string& android_assets, const std::string& ios_assets);
const Overlay& overlay();
const std::string& directory();  // ios_assets; empty if there is none

}  // namespace ipad_assets
