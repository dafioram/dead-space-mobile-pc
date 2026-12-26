// The levels the game can load: published/data/level_index.sb. Asking it for any other id crashes it.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "sbin.h"

namespace level_index {

// Empty if the file is missing or unreadable.
inline std::vector<std::string> level_ids(const std::vector<std::uint8_t>& file) {
    std::vector<std::string> ids;
    sbin::Database db;
    if (file.empty() || !db.parse(file)) return ids;
    const int level = db.find_struct("Level");
    const int id = level < 0 ? -1 : db.field_offset(level, "LevelId");
    if (id < 0) return ids;
    for (std::size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != 16 || int(db.array_struct(i)) != level) continue;
        const std::uint8_t* row = db.body(i);
        const std::uint32_t stride = db.array_stride(i);
        if (!row || stride < std::uint32_t(id) + 2) continue;
        for (std::uint32_t k = 0; k < db.array_count(i); ++k, row += stride) {
            std::uint16_t name = 0;
            std::memcpy(&name, row + id, sizeof name);
            if (const std::string& s = db.string(name); !s.empty()) ids.push_back(s);
        }
    }
    return ids;
}

}  // namespace level_index
