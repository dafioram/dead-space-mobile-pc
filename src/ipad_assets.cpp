#include "ipad_assets.h"

#include <algorithm>
#include <filesystem>
#include <system_error>

#include "host_file.h"
#include "log.h"

namespace ipad_assets {
namespace {

bool is_file(const std::string& root, std::string_view name) {
    std::error_code ec;
    return !root.empty() && std::filesystem::is_regular_file(host_file::path(root + "/" + std::string(name)), ec);
}

bool g_player_model_requested = false;
std::string g_directory;
Overlay g_overlay;

}  // namespace

Overlay::Overlay(std::string android_assets, std::string ios_assets, bool player_model) : ios_(std::move(ios_assets)) {
    for (std::size_t i = 0; i < kIpadOnly.size(); ++i) {
        served_[i] = is_file(ios_, kIpadOnly[i]) && !is_file(android_assets, kIpadOnly[i]);
        count_ += served_[i];
    }
    // Both files or neither: the animations belong to the model.
    player_model_ = player_model &&
                    std::all_of(kPlayerModel.begin(), kPlayerModel.end(), [&](auto name) { return is_file(ios_, name); });
}

std::optional<std::string> Overlay::find(std::string_view name) const {
    if (ios_.empty()) return {};
    const auto only = std::find(kIpadOnly.begin(), kIpadOnly.end(), name);
    const bool found = only != kIpadOnly.end()
                           ? served_[std::size_t(only - kIpadOnly.begin())]
                           : player_model_ && std::find(kPlayerModel.begin(), kPlayerModel.end(), name) != kPlayerModel.end();
    if (!found) return {};
    return ios_ + "/" + std::string(name);
}

void Overlay::add_to_listing(std::string_view folder, std::vector<std::string>& names) const {
    for (std::size_t i = 0; i < kIpadOnly.size(); ++i) {
        const auto slash = kIpadOnly[i].rfind('/');
        if (served_[i] && kIpadOnly[i].substr(0, slash) == folder) names.emplace_back(kIpadOnly[i].substr(slash + 1));
    }
}

void set_player_model_requested(bool on) { g_player_model_requested = on; }

void init(const std::string& android_assets, const std::string& ios_assets) {
    std::error_code ec;
    g_directory = std::filesystem::is_directory(host_file::path(ios_assets), ec) ? ios_assets : std::string();
    g_overlay = Overlay(android_assets, g_directory, g_player_model_requested);
    if (g_overlay.ipad_only_files())
        LOGI("iPad assets: %d file(s) that Android does not have can be used", g_overlay.ipad_only_files());
    if (g_overlay.player_model()) LOGI("iPad assets: using the iPad's player model (--ipad-player-model)");
    else if (g_player_model_requested) LOGW("--ipad-player-model: there is no iPad player model; import an iPad IPA with --ipa first");
}

const Overlay& overlay() { return g_overlay; }
const std::string& directory() { return g_directory; }

}  // namespace ipad_assets
