// The iPad's double-size interface pictures (texturepacks_ui/<name>~2x.m3g), used in place of <name>.m3g.
//
// An atlas is an .m3g file: one or two RGBA pages, and an SBIN table of where each sprite is. The game reads the scale of
// a sprite (content_scale) from that table, so it can use a ~2x file as it is and draws the same things from sharper
// pictures. What it takes from the table (im::TextureImage), in units of the layouts:
//   source_width/height / content_scale   size of the whole sprite
//   source_rect / content_scale           the part of it that was kept when its empty margin was cut off
//   dest_rect                             where that part is on the page
// A few sprites have another size in the ~2x files, mostly because more or less of the margin was kept. They would be
// drawn at another size or beside their place; use_sizes_of() corrects their entries.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ui_atlas {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::array<std::string_view, 9> kNames = {
    "achievements", "achievements_small", "checkpoints", "headphones", "splash_deadspace",
    "splash_ea",    "ui_frontend",        "ui_ingame",   "ui_loader",
};

// "published/texturepacks_ui/ui_ingame.m3g" -> "ui_ingame"; empty if it is not one of these.
std::string_view name_of(std::string_view asset);
std::string double_size_file(std::string_view name);  // path in the iPad's assets

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Rect&) const = default;
};
struct Page {
    int w = 0, h = 0;
    std::size_t pixels = 0;  // offset of its RGBA bytes, bottom row first
};
struct Sprite {
    std::string name;
    int page = 0, scale = 1, w = 0, h = 0;
    Rect source, dest;
};
struct Atlas {
    std::vector<Page> pages;
    std::vector<Sprite> sprites;
    const Sprite* find(std::string_view name) const;
};

bool read(const Bytes& file, Atlas& out);

// Gives the sprites of `twice` (a ~2x file) the sizes they have in `once`, with their visible part in the same place, and
// the usual look to the few that were redrawn. False, and nothing is changed, if `twice` cannot stand in for `once`.
// `corrected`: how many sprites had another size.
bool use_sizes_of(const Bytes& once, Bytes& twice, int* corrected = nullptr);

}  // namespace ui_atlas
