#include "custom_map.h"

#include <filesystem>
#include <fstream>
#include <mutex>

#include "elf_loader.h"
#include "host_file.h"
#include "log.h"
#include "memory.h"

namespace custom_map {
namespace {
constexpr std::string_view kList = "published/data/level_index.sb", kFolder = "published/maps/";
std::string g_environment;
std::shared_ptr<const Bytes> g_map, g_list;
std::mutex g_lock;  // the game asks from more than one thread
}  // namespace

bool active() { return g_map != nullptr; }

std::string open(const std::string& path, const std::function<bool(const std::string&)>& model_exists) {
    g_map.reset();
    std::error_code error;
    const std::filesystem::path file = host_file::path(path);
    if (!std::filesystem::is_regular_file(file, error)) return "There is no file \"" + path + "\".";
    std::ifstream in(file, std::ios::binary);
    Bytes bytes;
    if (!in.is_open() || !host_file::read_rest(in, bytes)) return "\"" + path + "\" cannot be read.";
    Scene scene;
    if (!read_scene(bytes, scene)) return "\"" + path + "\" is not a map of this game (NAME.scene.sb), or it is damaged.";
    if (scene.environment.empty()) return "\"" + path + "\" has no rooms: nothing in it comes from an environment model (env_*.m3g).";
    for (const std::string& model : scene.models)
        if (!model_exists(model)) return "\"" + path + "\" needs the model " + model + ", which your game files do not have.";
    if (!scene.has_start) LOGW("--map: the map has no player_start; the game may not know where to begin");
    g_environment = scene.environment;
    g_map = std::make_shared<const Bytes>(std::move(bytes));
    g_list.reset();
    LOGI("--map: a new game starts in %s (%zu bytes, environment %s)", host_file::utf8(file.filename()).c_str(), g_map->size(), g_environment.c_str());
    return {};
}

std::shared_ptr<const Bytes> asset(const std::string& path, const std::function<Bytes()>& list) {
    if (!g_map) return nullptr;
    if (path.starts_with(kFolder) && path.substr(kFolder.size()) == kMapFile) return g_map;
    if (path != kList) return nullptr;
    const std::lock_guard lock(g_lock);
    if (!g_list) {
        Bytes with;
        if (!put_in(list(), g_environment, with)) {
            LOGE("--map: cannot put the map into the game's level list");
            return nullptr;
        }
        g_list = std::make_shared<const Bytes>(std::move(with));
    }
    return g_list;
}

bool saves_are_apart(const std::string& data, const std::string& own) {
    if (data.empty()) return false;
    std::error_code error;
    const auto plain = [&](const std::string& folder) {
        auto p = std::filesystem::weakly_canonical(host_file::path(folder), error);
        return p.has_filename() ? p : p.parent_path();  // "saves/" is "saves"
    };
    const auto a = plain(data), b = plain(own);
    return !(a == b || std::filesystem::equivalent(a, b, error));
}

bool install() {
    if (!active()) return true;
    // GameObjectSlasher::canGrapple ends with: the level is not "01_gov_01".
    constexpr u32 kCompare = 0x170760, kExpected = 0xebffeb40;
    const u32 at = mem::ELF_BASE + kCompare;
    if (elf::find("_ZNK17GameObjectSlasher10canGrappleEv") != mem::ELF_BASE + 0x170714 || !mem::range_mapped(at, 4) || mem::r32(at) != kExpected) {
        LOGW("--map: unsupported library; Slashers will not grab the player");
        return false;
    }
    mem::w32(at, 0xe3a00001);  // MOV r0, #1
    return true;
}

}  // namespace custom_map
