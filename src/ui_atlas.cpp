#include "ui_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include "m3g_image.h"

namespace ui_atlas {
namespace {

constexpr std::string_view kFolder = "published/texturepacks_ui/", kExtension = ".m3g";

std::uint32_t get(const std::uint8_t* p, int bytes) {
    std::uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= std::uint32_t(p[i]) << (8 * i);
    return v;
}
void set16(std::uint8_t* p, int v) { p[0] = std::uint8_t(v), p[1] = std::uint8_t(v >> 8); }

// A part of the file that is read with bounds checks; outside it there are only zeros.
struct Part {
    std::size_t at = 0, size = 0;
    bool has(std::size_t offset, std::size_t bytes) const { return offset <= size && bytes <= size - offset; }
    std::uint32_t get(const Bytes& file, std::size_t offset, int bytes) const {
        return has(offset, std::size_t(bytes)) ? ui_atlas::get(&file[at + offset], bytes) : 0u;
    }
};

// The SBIN table (see sbin.h for the format): where its numbers are in the file.
struct Table {
    Part data, headers, fields;
    std::size_t data_hash = 0;
    std::vector<std::string> strings;
    int name = 0, texture = 0, scale = 0, w = 0, h = 0, source = 0, dest = 0, rect[4] = {};
    std::uint32_t rectangle = 0;
    std::vector<std::size_t> images;  // in `data`

    // Offset of a structure's values in `data`, if object `index` is one of type `type`.
    std::optional<std::size_t> object(const Bytes& file, std::size_t index, std::uint32_t type, std::size_t bytes) const {
        if (!headers.has(index * 4, 4)) return {};
        const std::uint32_t header = headers.get(file, index * 4, 4);
        const std::size_t at = header >> 3;
        if ((header & 7) != 0 || !data.has(at, 2 + bytes) || data.get(file, at, 2) != type) return {};
        return at + 2;
    }
};

constexpr std::size_t kImageBytes = 16, kRectangleBytes = 8;

bool read_table(const Bytes& file, Table& t) {
    m3g_image::Image2D first;
    if (!m3g_image::parse_image2d(file.data(), file.size(), first)) return false;
    const Part all{first.param_offset, first.param_bytes};
    if (!all.has(0, 8) || std::memcmp(&file[all.at], "SBIN", 4) != 0) return false;
    Part structs, strings;
    for (std::size_t p = 8; all.has(p, 12);) {
        const std::string_view tag(reinterpret_cast<const char*>(&file[all.at + p]), 4);
        const std::size_t size = all.get(file, p + 4, 4);
        if (!all.has(p + 12, size)) return false;
        const Part part{all.at + p + 12, size};
        if (tag == "STRU") structs = part;
        else if (tag == "FIEL") t.fields = part;
        else if (tag == "OHDR") t.headers = part;
        else if (tag == "STRS") strings = part;
        else if (tag == "DATA") t.data = part, t.data_hash = all.at + p + 8;
        p = (p + 12 + size + 3) & ~std::size_t(3);
    }
    for (std::size_t p = 4; strings.has(p, 4);) {
        const std::size_t size = strings.get(file, p, 4);
        if (!strings.has(p + 4, size)) return false;
        t.strings.emplace_back(reinterpret_cast<const char*>(&file[strings.at + p + 4]), size);
        p += 4 + size;
    }
    const auto string = [&](std::uint32_t index) { return index >= 1 && index <= t.strings.size() ? std::string_view(t.strings[index - 1]) : std::string_view(); };
    const auto find_struct = [&](std::string_view name) {
        for (std::uint32_t i = 0; structs.has(i * 6u, 6); ++i)
            if (string(structs.get(file, i * 6u, 2)) == name) return int(i);
        return -1;
    };
    const int image = find_struct("Image"), rectangle = find_struct("Rectangle");
    if (image < 0 || rectangle < 0) return false;
    bool ok = true;
    const auto field = [&](int of, std::string_view name, std::uint32_t type, std::size_t end) {
        const std::size_t first_field = structs.get(file, std::size_t(of) * 6 + 2, 2), count = structs.get(file, std::size_t(of) * 6 + 4, 2);
        for (std::size_t i = first_field; i < first_field + count; ++i) {
            const std::uint32_t offset = t.fields.get(file, i * 8 + 4, 2);
            if (string(t.fields.get(file, i * 8, 2)) == name && t.fields.get(file, i * 8 + 2, 2) == type && offset < end) return int(offset);
        }
        ok = false;
        return 0;
    };
    constexpr std::uint32_t kInt8 = 1, kUint16 = 4, kString = 13, kObject = 15;
    t.name = field(image, "name", kString, kImageBytes - 1);
    t.texture = field(image, "texture", kInt8, kImageBytes);
    t.scale = field(image, "content_scale", kInt8, kImageBytes);
    t.w = field(image, "source_width", kUint16, kImageBytes - 1);
    t.h = field(image, "source_height", kUint16, kImageBytes - 1);
    t.source = field(image, "source_rect", kObject, kImageBytes - 3);
    t.dest = field(image, "dest_rect", kObject, kImageBytes - 3);
    const char* const sides[4] = {"x", "y", "width", "height"};
    for (int i = 0; i < 4; ++i) t.rect[i] = field(rectangle, sides[i], kUint16, kRectangleBytes - 1);
    if (!ok) return false;
    t.rectangle = std::uint32_t(rectangle);
    for (std::size_t i = 0; t.headers.has(i * 4, 4); ++i)
        if (const auto at = t.object(file, i, std::uint32_t(image), kImageBytes)) t.images.push_back(*at);
    return !t.images.empty();
}

std::optional<std::size_t> rect_at(const Bytes& file, const Table& t, std::size_t image, int field) {
    return t.object(file, t.data.get(file, image + std::size_t(field), 4), t.rectangle, kRectangleBytes);
}

bool read_rect(const Bytes& file, const Table& t, std::size_t image, int field, Rect& out) {
    const auto at = rect_at(file, t, image, field);
    if (!at) return false;
    const auto side = [&](int i) { return int(t.data.get(file, *at + std::size_t(t.rect[i]), 2)); };
    out = {side(0), side(1), side(2), side(3)};
    return true;
}

void write_rect(Bytes& file, const Table& t, std::size_t image, int field, const Rect& r) {
    const auto at = rect_at(file, t, image, field);
    const int sides[4] = {r.x, r.y, r.w, r.h};
    for (int i = 0; at && i < 4; ++i) set16(&file[t.data.at + *at + std::size_t(t.rect[i])], sides[i]);
}

bool read(const Bytes& file, Table& table, Atlas& out) {
    out = {};
    if (!read_table(file, table)) return false;
    m3g_image::Image2D page;
    for (unsigned i = 0; m3g_image::parse_image2d(file.data(), file.size(), page, nullptr, i); ++i) {
        if (page.format != m3g_image::kFormatRgba || page.is_mutable || page.width == 0 || page.height == 0 || page.width > 8192 ||
            page.height > 8192 || page.pixel_bytes < std::size_t(page.width) * page.height * 4)
            return false;
        out.pages.push_back({int(page.width), int(page.height), page.pixel_offset});
    }
    for (const std::size_t image : table.images) {
        const auto value = [&](int field, int bytes) { return int(table.data.get(file, image + std::size_t(field), bytes)); };
        Sprite s;
        const std::size_t name = std::size_t(value(table.name, 2));
        if (name < 1 || name > table.strings.size()) return false;
        s.name = table.strings[name - 1];
        s.page = value(table.texture, 1), s.scale = value(table.scale, 1), s.w = value(table.w, 2), s.h = value(table.h, 2);
        if (!read_rect(file, table, image, table.source, s.source) || !read_rect(file, table, image, table.dest, s.dest)) return false;
        if (s.scale < 1 || std::size_t(s.page) >= out.pages.size()) return false;
        const Page& on = out.pages[std::size_t(s.page)];
        if (s.dest.x + s.dest.w > on.w || s.dest.y + s.dest.h > on.h) return false;
        out.sprites.push_back(std::move(s));
    }
    return true;
}

struct Span {
    float from = 0, to = 0;
};

// The pixel of a page `x`, `y` from the corner of a sprite's `dest`, which may be next to it.
std::size_t pixel(const Atlas& atlas, const Sprite& s, int x, int y) {
    const Page& page = atlas.pages[std::size_t(s.page)];
    return page.pixels + (std::size_t(page.h - 1 - (s.dest.y + y)) * std::size_t(page.w) + std::size_t(s.dest.x + x)) * 4;
}

// Whether the row or column `distance` outside a sprite repeats its edge, as it does where an atlas keeps sprites apart.
bool repeats_edge(const Bytes& file, const Atlas& atlas, const Sprite& s, bool across, bool far_side, int distance) {
    const Page& page = atlas.pages[std::size_t(s.page)];
    const int length = across ? s.dest.h : s.dest.w, size = across ? s.dest.w : s.dest.h;
    const int edge = far_side ? size - 1 : 0, out = far_side ? size - 1 + distance : -distance;
    const int place = (across ? s.dest.x : s.dest.y) + out;
    if (size < 1 || place < 0 || place >= (across ? page.w : page.h)) return false;
    for (int i = 0; i < length; ++i) {
        const std::size_t a = across ? pixel(atlas, s, edge, i) : pixel(atlas, s, i, edge);
        const std::size_t b = across ? pixel(atlas, s, out, i) : pixel(atlas, s, i, out);
        if (!std::equal(&file[a], &file[a] + 4, &file[b])) return false;
    }
    return true;
}

// Paints the picture of `a` over that of `b`, and over the copies of its edges.
void paint(const Bytes& once, const Atlas& small, const Sprite& a, Bytes& twice, const Atlas& large, const Sprite& b) {
    int border[4] = {};  // left, right, top, bottom
    for (int side = 0; side < 4; ++side)
        while (border[side] < 4 && repeats_edge(twice, large, b, side < 2, side % 2 != 0, border[side] + 1)) ++border[side];
    for (int y = -border[2]; y < b.dest.h + border[3]; ++y)
        for (int x = -border[0]; x < b.dest.w + border[1]; ++x) {
            const int from_x = std::clamp(x, 0, b.dest.w - 1) * a.dest.w / b.dest.w, from_y = std::clamp(y, 0, b.dest.h - 1) * a.dest.h / b.dest.h;
            std::copy_n(&once[pixel(small, a, from_x, from_y)], 4, &twice[pixel(large, b, x, y)]);
        }
}

// The strips that frames are stretched from are one unit wide. In the iPad's ~2x files some are drawn half a unit beside the
// corners they join. How many pixels (-1, 0 or 1) the strip `b` has to move along its length to match `a`.
int strip_offset(const Bytes& once, const Atlas& small, const Sprite& a, const Bytes& twice, const Atlas& large, const Sprite& b, bool across) {
    const auto alpha = [across](const Bytes& file, const Atlas& atlas, const Sprite& s, int along) {
        const int i = along - (across ? s.source.x : s.source.y);
        if (i < 0 || i >= (across ? s.dest.w : s.dest.h)) return 0;
        return int(file[(across ? pixel(atlas, s, i, 0) : pixel(atlas, s, 0, i)) + 3]);
    };
    long difference[3] = {};
    for (int move = -1; move <= 1; ++move)
        for (int i = 0; i < (across ? b.w : b.h); ++i)
            difference[move + 1] += std::abs(alpha(once, small, a, i / 2) - alpha(twice, large, b, i - move));
    for (const int move : {-1, 1})
        if (difference[move + 1] * 2 < difference[1] && difference[move + 1] < difference[1 - move]) return move;
    return 0;
}

// The visible part of a sprite, in pixels from the corner of its `dest`: more than half as opaque as its most opaque pixel,
// so that glows and shadows, which the two sizes cut off differently, do not count.
bool visible(const Bytes& file, const Atlas& atlas, const Sprite& s, Span& across, Span& down) {
    const auto alpha = [&](int x, int y) { return int(file[pixel(atlas, s, x, y) + 3]); };
    int most = 0;
    for (int y = 0; y < s.dest.h; ++y)
        for (int x = 0; x < s.dest.w; ++x) most = std::max(most, alpha(x, y));
    if (!most) return false;
    int x0 = s.dest.w, x1 = 0, y0 = s.dest.h, y1 = 0;
    for (int y = 0; y < s.dest.h; ++y)
        for (int x = 0; x < s.dest.w; ++x)
            if (alpha(x, y) * 2 > most) x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
    across = {float(x0), float(x1)}, down = {float(y0), float(y1)};
    return true;
}

// The average colour of that part, as it is drawn, and how opaque it is.
std::array<float, 4> look(const Bytes& file, const Atlas& atlas, const Sprite& s, const Span& across, const Span& down) {
    std::array<std::uint64_t, 4> sum{};
    std::uint64_t count = 0;
    for (int y = int(down.from); y < int(down.to); ++y)
        for (int x = int(across.from); x < int(across.to); ++x, ++count) {
            const std::uint8_t* p = &file[pixel(atlas, s, x, y)];
            for (std::size_t i = 0; i < 3; ++i) sum[i] += std::uint64_t(p[i]) * p[3];
            sum[3] += p[3];
        }
    if (!count || !sum[3]) return {};
    const auto mean = [&](std::size_t i) { return float(sum[i]) / float(sum[3]); };
    return {mean(0), mean(1), mean(2), float(sum[3]) / float(count)};
}

bool redrawn(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    for (std::size_t i = 0; i < 4; ++i)
        if (std::fabs(a[i] - b[i]) > 60.0f) return true;
    return false;
}

// One axis of a sprite: its whole size, the part that was kept, the visible part (in pixels from the start of the kept
// part) and where the kept part is on the page.
struct Axis {
    int whole, at, size;
    Span visible;
    int page_at;
};

// Usually the two files have the same picture, a pixel larger or smaller. If not, its margins differ: with `b` made as
// large as `a`, what is visible would be more than a layout unit off.
bool same_picture(const Axis& a, int a_scale, const Axis& b) {
    const float to_b = float(b.whole) / float(a.whole), unit = float(a.whole) / float(a_scale) / float(b.whole);
    return std::fabs((float(a.at) + a.visible.from) * to_b - (float(b.at) + b.visible.from)) * unit <= 1.0f &&
           std::fabs((float(a.at) + a.visible.to) * to_b - (float(b.at) + b.visible.to)) * unit <= 1.0f;
}

// Makes `b`, of the ~2x file, as large as `a`. The same picture goes edge to edge, so that pieces of a frame still meet;
// otherwise the visible parts are laid over each other.
void fit(const Axis& a, int a_scale, Axis& b, int b_scale, bool same) {
    const float a_from = (float(a.at) + a.visible.from) / float(a_scale), a_to = (float(a.at) + a.visible.to) / float(a_scale);
    // layout units per pixel of `b`
    const float unit = same ? float(a.whole) / float(a_scale) / float(b.whole) : (a_to - a_from) / (b.visible.to - b.visible.from);
    float left = same ? float(b.at) * unit : a_from - b.visible.from * unit;
    if (left < 0) {  // the table cannot say "outside the sprite": leave that much of the margin out
        const int cut = std::min(int(std::ceil(-left / unit - 0.001f)), b.size - 1);
        b.page_at += cut, b.size -= cut, left = std::max(0.0f, left + float(cut) * unit);
    }
    const int from = int(std::lround(left)), to = int(std::lround(left + float(b.size) * unit));
    b.whole = a.whole / a_scale * b_scale, b.at = from * b_scale, b.size = std::max(1, to - from) * b_scale;
}

}  // namespace

std::string_view name_of(std::string_view asset) {
    if (!asset.starts_with(kFolder) || !asset.ends_with(kExtension)) return {};
    asset.remove_prefix(kFolder.size()), asset.remove_suffix(kExtension.size());
    return std::find(kNames.begin(), kNames.end(), asset) == kNames.end() ? std::string_view() : asset;
}

std::string double_size_file(std::string_view name) { return std::string(kFolder) + std::string(name) + "~2x" + std::string(kExtension); }

const Sprite* Atlas::find(std::string_view name) const {
    const auto it = std::find_if(sprites.begin(), sprites.end(), [&](const Sprite& s) { return s.name == name; });
    return it == sprites.end() ? nullptr : &*it;
}

bool read(const Bytes& file, Atlas& out) {
    Table table;
    return read(file, table, out);
}

bool use_sizes_of(const Bytes& once, Bytes& twice, int* corrected) {
    Atlas small, large;
    Table table;
    if (!read(once, small) || !read(twice, table, large)) return false;
    for (const Sprite& a : small.sprites)
        if (!large.find(a.name)) return false;
    int changed = 0;
    for (const Sprite& a : small.sprites) {
        const Sprite* b = large.find(a.name);
        const std::size_t image = table.images[std::size_t(b - large.sprites.data())];
        Axis ax{a.w, a.source.x, a.source.w, {}, a.dest.x}, ay{a.h, a.source.y, a.source.h, {}, a.dest.y};
        Axis bx{b->w, b->source.x, b->source.w, {}, b->dest.x}, by{b->h, b->source.y, b->source.h, {}, b->dest.y};
        if (!a.w || !a.h || !b->w || !b->h || !visible(once, small, a, ax.visible, ay.visible) || !visible(twice, large, *b, bx.visible, by.visible))
            continue;  // nothing to see either way
        if (redrawn(look(once, small, a, ax.visible, ay.visible), look(twice, large, *b, bx.visible, by.visible))) {
            // Another look, not only a sharper one (bars of the options and of scrolling lists, red of the results): keep
            // the usual one.
            paint(once, small, a, twice, large, *b);
        }
        if (b->w / b->scale == a.w / a.scale && b->h / b->scale == a.h / a.scale) {
            // The game divides whole numbers. A kept part that starts or ends in the middle of a layout unit would be
            // drawn up to one unit off, which shows where pieces of a frame meet: take in the copy of its edge beside it.
            Rect source = b->source, dest = b->dest;
            if (b->scale != 2) continue;
            if (a.scale == 1 && (a.w == 1 || a.h == 1) && a.w != a.h && a.dest.w && a.dest.h && b->dest.w && b->dest.h) {
                const bool across = a.h == 1;
                const int move = strip_offset(once, small, a, twice, large, *b, across), whole = across ? b->w : b->h;
                int &at = across ? source.x : source.y, &size = across ? source.w : source.h;
                int &page_at = across ? dest.x : dest.y, &page_size = across ? dest.w : dest.h;
                at += move;
                if (at < 0) ++at, --size, ++page_at, --page_size;
                if (at + size > whole) --size, --page_size;
            }
            const auto beside = [&](bool horizontally, bool far_side) {
                Sprite now = *b;
                now.dest = dest;
                return repeats_edge(twice, large, now, horizontally, far_side, 1);
            };
            if (source.x % 2 && beside(true, false)) --source.x, ++source.w, --dest.x, ++dest.w;
            if (source.y % 2 && beside(false, false)) --source.y, ++source.h, --dest.y, ++dest.h;
            if ((source.x + source.w) % 2 && source.x + source.w < b->w && beside(true, true)) ++source.w, ++dest.w;
            if ((source.y + source.h) % 2 && source.y + source.h < b->h && beside(false, true)) ++source.h, ++dest.h;
            write_rect(twice, table, image, table.source, source);
            write_rect(twice, table, image, table.dest, dest);
            continue;
        }
        const int page_w = b->dest.w + b->dest.x, page_h = b->dest.h + b->dest.y;
        const bool same = same_picture(ax, a.scale, bx) && same_picture(ay, a.scale, by);
        fit(ax, a.scale, bx, b->scale, same), fit(ay, a.scale, by, b->scale, same);
        std::uint8_t* p = &twice[table.data.at + image];
        set16(p + table.w, bx.whole), set16(p + table.h, by.whole);
        write_rect(twice, table, image, table.source, {bx.at, by.at, bx.size, by.size});
        write_rect(twice, table, image, table.dest, {bx.page_at, by.page_at, page_w - bx.page_at, page_h - by.page_at});
        ++changed;
    }
    std::uint32_t hash = 0x811c9dc5u;
    for (std::size_t i = 0; i < table.data.size; ++i) hash = (hash * 0x01000193u) ^ twice[table.data.at + i];
    for (int i = 0; i < 4; ++i) twice[table.data_hash + std::size_t(i)] = std::uint8_t(hash >> (8 * i));
    if (corrected) *corrected = changed;
    return true;
}

}  // namespace ui_atlas
