// Which userdata folder a start uses, with and without RecompLauncher. All save files are synthetic.
#include "profile_folder.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "save_fixture.h"
#include "save_io.h"

namespace fs = std::filesystem;
using profile_folder::Reason;
using Flags = std::vector<std::pair<std::string, int>>;

namespace {

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1);                                                \
        }                                                                \
    } while (0)

// A settings.sb as the game writes it: one dictionary with a number, then the flags as booleans. The game does not leave
// bytes before the dictionary (`before`) or before a flag's value (`gap`), but the format allows it.
save_fixture::Bytes settings(const Flags& flags, size_t before = 0, size_t gap = 0) {
    using namespace save_fixture;
    Bytes strings, headers, data, symbols, out{'S', 'B', 'I', 'N'};
    u32(strings, uint32_t(flags.size() + 1));
    const auto text = [&](const std::string& s) { u32(strings, uint32_t(s.size())); strings.insert(strings.end(), s.begin(), s.end()); };
    text("brightness");
    for (const auto& f : flags) text(f.first);
    data.resize(before);
    u16(data, uint16_t(flags.size() + 1)), u16(data, uint16_t(4 + 12 + 10 * flags.size() - (gap ? 0 : 1)));  // (without the last padding byte)
    u16(data, 1), u16(data, 10), u16(data, 12), u16(data, 0), u32(data, 0x3f000000);
    for (size_t i = 0; i < flags.size(); i++) {
        u16(data, uint16_t(i + 2)), u16(data, 9), u32(data, uint32_t(data.size() + 4 - before + gap));
        data.insert(data.end(), gap, 0);
        data.push_back(uint8_t(flags[i].second));
        if (!gap) data.push_back(0);
    }
    u32(headers, uint32_t(before << 3 | 1)), u32(symbols, 0), u32(out, 2);
    chunk(out, "STRU", {}), chunk(out, "FIEL", {}), chunk(out, "ENUM", {}), chunk(out, "OHDR", headers);
    chunk(out, "DATA", data), chunk(out, "STRS", strings), chunk(out, "SYMB", symbols);
    return out;
}

const Flags kMenuOnly{{"launched_with_active_profile", 0}, {"profile02_active", 0}, {"profile01_active", 0}};
const Flags kSlot1{{"profile_active", 1}, {"profile00_active", 1}, {"profile02_active", 0}, {"profile01_active", 0}};
const Flags kSlot3{{"profile_active", 1}, {"profile00_active", 0}, {"profile02_active", 1}, {"profile01_active", 0}};
const Flags kDeleted{{"profile_active", 1}, {"profile00_active", 0}, {"profile02_active", 0}, {"profile01_active", 0}};

struct Install {
    fs::path root, game, launcher;
    explicit Install(const char* name) {
        root = fs::temp_directory_path() / (std::string("deadspace-profile-folder-") + name + "-" + std::to_string(std::rand()));
        fs::remove_all(root);
        game = root / fs::path(u8"Dead Sp\u00e4ce"), launcher = game / "recompdata";
        fs::create_directories(launcher);
    }
    ~Install() { std::error_code ec; fs::remove_all(root, ec); }
    static void write(const fs::path& userdata, const save_fixture::Bytes& bytes, const char* file = "settings.sb") {
        const fs::path dir = userdata / "data/data/com.ea.deadspace/files/var";
        fs::create_directories(dir);
        std::ofstream(dir / file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    fs::path old_saves() const { return game / "userdata"; }
    fs::path launcher_saves() const { return launcher / "userdata"; }
    std::string base() const { return save_io::path_utf8(game) + "/"; }
    // As the launcher starts it: with Easy Setup (--data) or without.
    Reason start(bool easy_setup) const {
        const std::string data = easy_setup ? save_io::path_utf8(launcher) + "/userdata" : "";
        const auto c = profile_folder::choose(base(), data, save_io::path_utf8(launcher));
        CHECK(c.reason == Reason::launcher || c.reason == Reason::kept_old);
        const fs::path want = c.reason == Reason::launcher ? launcher_saves() : old_saves();
        CHECK(save_io::utf8_path(c.path).lexically_normal() == want.lexically_normal());
        return c.reason;
    }
    // Both ways of starting lead to the same saves.
    bool uses(Reason want) const { return start(true) == want && start(false) == want; }
};

void test_without_a_launcher() {
    Install g("plain");
    auto c = profile_folder::choose(g.base(), "", "");
    CHECK(c.reason == Reason::beside_game && c.path == g.base() + "userdata");
    c = profile_folder::choose(g.base(), "D:/somewhere", "");
    CHECK(c.reason == Reason::given && c.path == "D:/somewhere");
}

void test_the_players_own_folder_wins() {
    Install g("own");
    Install::write(g.old_saves(), settings(kSlot1));
    const std::string own = save_io::path_utf8(g.root / "my saves");
    const auto c = profile_folder::choose(g.base(), own, save_io::path_utf8(g.launcher));
    CHECK(c.reason == Reason::given && c.path == own);
}

void test_launcher_folder_is_the_default() {
    Install g("new");
    CHECK(g.uses(Reason::launcher));  // nothing anywhere
    Install::write(g.old_saves(), settings(kMenuOnly));
    CHECK(g.uses(Reason::launcher));  // nothing worth keeping
    Install::write(g.old_saves(), settings(kDeleted));
    CHECK(g.uses(Reason::launcher));
}

void test_old_saves_are_kept() {
    for (const Flags& old : {kSlot1, kSlot3}) {
        Install g("old");
        Install::write(g.old_saves(), settings(old));
        CHECK(g.uses(Reason::kept_old));
        Install::write(g.launcher_saves(), settings(kMenuOnly));  // the empty game after switching to Easy Setup
        Install::write(g.launcher_saves(), {}, "00_CheckpointSave.sb");
        CHECK(g.uses(Reason::kept_old));
    }
}

// Each way of starting keeps the saves it opened in v1.4.
void test_games_in_both_folders() {
    for (const Flags& flags : {kSlot1, kSlot3, kDeleted}) {  // (deleting a slot must not bring old saves back)
        Install g("both");
        Install::write(g.old_saves(), settings(kSlot1));
        Install::write(g.launcher_saves(), settings(flags));
        CHECK(g.start(true) == Reason::launcher);
        CHECK(g.start(false) == Reason::kept_old);
        for (const Flags& old : {kMenuOnly, kDeleted}) {  // no game left in the old one
            Install::write(g.old_saves(), settings(old));
            CHECK(g.uses(Reason::launcher));
        }
    }
}

void test_damaged_files() {
    auto cut = settings(kSlot1);
    cut.resize(cut.size() / 2);
    Install g("damaged");
    Install::write(g.old_saves(), cut);
    CHECK(g.uses(Reason::launcher));  // unreadable old saves are no reason to leave the launcher's folder
    Install::write(g.old_saves(), settings(kSlot1));
    Install::write(g.launcher_saves(), cut);
    CHECK(g.start(true) == Reason::launcher);  // something was there: the game reports it, nothing is hidden
    CHECK(g.start(false) == Reason::kept_old);

    Install h("no-settings");
    Install::write(h.old_saves(), settings(kSlot1));
    Install::write(h.launcher_saves(), settings(kSlot1), "00_CheckpointSave.sb");
    CHECK(h.start(true) == Reason::launcher);
}

void test_unusual_layouts() {
    for (size_t before : {0, 1, 2})
        for (size_t gap : {0, 1}) {
            Install g("layout");
            Install::write(g.old_saves(), settings(kSlot3, before, gap));
            CHECK(g.uses(Reason::kept_old));
            Install::write(g.old_saves(), settings(kDeleted, before, gap));
            CHECK(g.uses(Reason::launcher));
        }
}

// A settings.sb that opens but cannot be read, as on a failing disk.
void test_read_errors() {
    Install g("read-error");
    Install::write(g.old_saves(), settings(kSlot1));
    Install::write(g.launcher_saves(), settings(kMenuOnly));
    CHECK(g.uses(Reason::kept_old));
    const fs::path file = g.launcher_saves() / "data/data/com.ea.deadspace/files/var/settings.sb";
#if defined(_WIN32)
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE && LockFile(h, 0, 0, 1, 0));
#elif defined(__linux__)
    fs::remove(file);
    fs::create_symlink("/proc/self/mem", file);  // a regular file whose first page is never readable
    CHECK(fs::is_regular_file(file));
#endif
#if defined(_WIN32) || defined(__linux__)
    CHECK(g.start(true) == Reason::launcher);  // something is there: the game reports it, nothing is hidden
    CHECK(g.start(false) == Reason::kept_old);
#endif
#ifdef _WIN32
    CloseHandle(h);
#endif
}

void test_nothing_is_written() {
    Install g("readonly");
    Install::write(g.old_saves(), settings(kSlot1));
    CHECK(g.uses(Reason::kept_old));
    CHECK(!fs::exists(g.launcher_saves()));
}

}  // namespace

int main() {
    test_without_a_launcher();
    test_the_players_own_folder_wins();
    test_launcher_folder_is_the_default();
    test_old_saves_are_kept();
    test_games_in_both_folders();
    test_damaged_files();
    test_unusual_layouts();
    test_read_errors();
    test_nothing_is_written();
    std::puts("profile_folder_tests passed");
}
