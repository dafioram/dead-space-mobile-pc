// Importing the player's own game files at startup: from --apk / --ipa, or from an .apk and an .ipa that were
// simply put next to the executable.
#pragma once
#include <string>
#include <string_view>

namespace drop_in {

struct Request {
    std::string base;      // the executable's folder
    std::string gamedata;  // where the game files go (--game-dir, or gamedata/ beside the executable)
    std::string apk, ipa;  // --apk / --ipa; empty = not given
    bool game_dir_given = false, assets_given = false;  // --game-dir / --assets: nothing is picked up by itself
};

enum class Result {
    ok = 0,
    apk_failed,       // no usable game data: startup stops
    ipa_failed,       // the --ipa that was asked for could not be imported: startup stops
    drop_in_ipa_failed,  // the optional .ipa beside the executable is no good: the game can start without it
};

// The first regular file in `dir`, by name, with this extension in any letter case ("" if there is none).
// Hidden files are skipped: copying from a Mac leaves "._game.apk" files that are not archives.
std::string find_beside(const std::string& dir, std::string_view extension);

// APK first, then IPA:
// - an .apk beside the executable is used while there is no gamedata/libDeadSpace.so yet;
// - an .ipa beside it is used once there is one and gamedata/ios_assets does not exist yet, so it can be added
//   at any time, and never leaves iOS assets behind without a game to go with them.
Result import_game_data(const Request& request);

}  // namespace drop_in
