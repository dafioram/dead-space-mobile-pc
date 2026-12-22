#include "drop_in_import.h"

#include <algorithm>
#include <filesystem>

#include "apk.h"
#include "log.h"
#include "log_path.h"

namespace drop_in {
namespace {

namespace fs = std::filesystem;

fs::path path(const std::string& utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}
std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

}  // namespace

std::string find_beside(const std::string& dir, std::string_view extension) {
    std::string first, first_name;
    std::error_code ec;
    for (fs::directory_iterator it(path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type_error;
        if (!it->is_regular_file(type_error) || type_error) continue;
        const std::string name = utf8(it->path().filename());
        if (name.empty() || name[0] == '.' || lower(utf8(it->path().extension())) != extension) continue;
        if (first.empty() || name < first_name) first = utf8(it->path()), first_name = name;
    }
    return first;
}

Result import_game_data(const Request& r) {
    const std::string ios_assets = r.gamedata + "/ios_assets";
    const bool may_scan = !r.game_dir_given && !r.assets_given;
    const auto has_game = [&] {
        std::error_code ec;
        return fs::exists(path(r.gamedata + "/libDeadSpace.so"), ec);
    };

    std::string apk = r.apk;
    if (may_scan && apk.empty() && !has_game()) apk = find_beside(r.base, ".apk");
    if (!apk.empty()) {
        LOGI("importing game data from %s ...", logging::display_path(apk).c_str());
        if (!apk::import(apk, r.gamedata)) return Result::apk_failed;
    }

    std::string ipa = r.ipa;
    if (may_scan && r.apk.empty() && ipa.empty() && has_game()) {
        std::error_code ec;  // (anything there, or that cannot be looked at, counts as staged)
        if (fs::symlink_status(path(ios_assets), ec).type() == fs::file_type::not_found) ipa = find_beside(r.base, ".ipa");
    }
    if (!ipa.empty()) {
        LOGI("importing iOS/iPad assets from %s ...", logging::display_path(ipa).c_str());
        if (!apk::import_ipa(ipa, ios_assets)) return r.ipa.empty() ? Result::drop_in_ipa_failed : Result::ipa_failed;
    }
    return Result::ok;
}

}  // namespace drop_in
