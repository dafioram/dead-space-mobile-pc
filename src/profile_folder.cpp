#include "profile_folder.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "save_io.h"
#include "save_validation.h"

namespace profile_folder {
namespace {

namespace fs = std::filesystem;

struct Slots {
    bool in_use = false;   // a slot has a game
    bool started = false;  // a game was started here at some time, even if its slot was deleted since
};

uint32_t le(std::span<const uint8_t> b, size_t p, size_t n) {
    uint32_t v = 0;
    for (size_t i = 0; i < n && p + i < b.size(); i++) v |= uint32_t(b[p + i]) << (8 * i);
    return v;
}

// The slot flags of a settings.sb (docs/SAVE_FORMAT.md). A folder where only the menu was opened has the file, but
// without profile_active; deleting a slot clears that slot's flag and leaves profile_active set.
bool read_slots(std::span<const uint8_t> file, Slots& out) {
    if (save_validation::inspect(file).status != save_validation::Status::valid) return false;
    std::span<const uint8_t> headers, data, strings;
    for (size_t p = 8; p + 12 <= file.size();) {
        const std::string tag(file.begin() + p, file.begin() + p + 4);
        const size_t size = le(file, p + 4, 4);
        const auto body = file.subspan(p + 12, size);
        if (tag == "OHDR") headers = body;
        if (tag == "DATA") data = body;
        if (tag == "STRS") strings = body;
        p = (p + 12 + size + 3) & ~size_t(3);
    }
    std::vector<std::string> names;
    for (size_t p = 4; p + 4 <= strings.size();) {
        const size_t size = le(strings, p, 4);
        if (size > strings.size() - p - 4) return false;
        names.emplace_back(strings.begin() + p + 4, strings.begin() + p + 4 + size);
        p += 4 + size;
    }
    const size_t root = le(headers, 0, 4) >> 3;
    size_t entry = root + 4;
    for (uint32_t i = 0, count = le(data, root, 2); i < count && entry + 8 <= data.size(); i++) {
        const uint32_t key = le(data, entry, 2), type = le(data, entry + 2, 2);
        const size_t offset = le(data, entry + 4, 4), value = root + offset;
        size_t size = 4;
        if (type == 1 || type == 2 || type == 9) size = 1;
        else if (type == 3 || type == 4 || type == 12 || type == 13 || type == 20) size = 2;
        else if (type == 7 || type == 8 || type == 11) size = 8;
        if (type == 9 && key >= 1 && key <= names.size() && value < data.size() && data[value]) {
            const std::string& name = names[key - 1];
            if (name == "profile_active") out.started = true;
            if (name == "profile00_active" || name == "profile01_active" || name == "profile02_active")
                out.in_use = out.started = true;
        }
        const size_t next = root + ((offset + size + 1) & ~size_t(1));  // entries are aligned within the dictionary
        if (next <= entry) return false;
        entry = next;
    }
    return true;
}

fs::path saves_in(const fs::path& userdata) { return userdata / "data/data/com.ea.deadspace/files/var"; }

// False if the file is there but cannot be understood.
bool slots_of(const fs::path& userdata, Slots& out) {
    const fs::path file = saves_in(userdata) / "settings.sb";
    std::error_code ec;
    const auto type = fs::status(file, ec).type();
    if (type == fs::file_type::not_found) return true;
    if (type != fs::file_type::regular) return false;
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) return false;
    std::string bytes;  // (istreambuf_iterator throws on a read error with libstdc++)
    char block[4096];
    while (in.read(block, sizeof block) || in.gcount() > 0) bytes.append(block, size_t(in.gcount()));
    if (in.bad()) return false;
    return read_slots({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}, out);
}

// A checkpoint without a readable settings.sb: something is wrong, but it is not a new folder.
bool has_checkpoint(const fs::path& userdata) {
    std::error_code ec;
    for (const char* name : {"00_CheckpointSave.sb", "01_CheckpointSave.sb", "02_CheckpointSave.sb"})
        if (fs::exists(saves_in(userdata) / name, ec)) return true;
    return false;
}

bool never_played(const fs::path& userdata) {
    std::error_code ec;
    Slots slots;
    if (!slots_of(userdata, slots) || slots.started) return false;
    return fs::exists(saves_in(userdata) / "settings.sb", ec) || !has_checkpoint(userdata);
}

bool has_game(const fs::path& userdata) {
    Slots slots;
    return slots_of(userdata, slots) && slots.in_use;
}

bool same_folder(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return a.lexically_normal() == b.lexically_normal() || fs::equivalent(a, b, ec);
}

}  // namespace

Choice choose(const std::string& base, const std::string& data, const std::string& launcher_data) {
    const std::string beside = base + "userdata";
    if (launcher_data.empty()) return data.empty() ? Choice{beside, Reason::beside_game} : Choice{data, Reason::given};
    const fs::path launcher = save_io::utf8_path(launcher_data) / "userdata", old = save_io::utf8_path(beside);
    if (!data.empty() && !same_folder(save_io::utf8_path(data), launcher)) return {data, Reason::given};  // the player's own
    // Without --data (Easy Setup skipped), v1.4 used the old folder even if the launcher's had a game too: keep to it, or
    // an update would seem to lose the player's progress.
    if (!same_folder(launcher, old) && (data.empty() || never_played(launcher)) && has_game(old)) return {beside, Reason::kept_old};
    return {data.empty() ? save_io::path_utf8(launcher) : data, Reason::launcher};
}

std::string launcher_data() {
#ifdef _WIN32
    const wchar_t* value = _wgetenv(L"RECOMPLAUNCHER_DATA");
#else
    const char* value = std::getenv("RECOMPLAUNCHER_DATA");
#endif
    if (!value || !*value) return {};
    const fs::path path(value);
    return path.is_absolute() ? save_io::path_utf8(path) : std::string();
}

}  // namespace profile_folder
