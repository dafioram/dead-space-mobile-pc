// The iPad's double-size interface atlases in place of the normal ones. All atlases here are synthetic.
#include "ui_atlas.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "save_fixture.h"

namespace {

using ui_atlas::Atlas;
using ui_atlas::Bytes;
using ui_atlas::Rect;
using ui_atlas::Sprite;

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

struct Color {
    std::uint8_t r = 0, g = 0, b = 0, a = 0;
};
struct Picture {
    int w, h;
    std::vector<Color> px;
    Picture(int width, int height, Color fill = {}) : w(width), h(height), px(std::size_t(width * height), fill) {}
    Color& at(int x, int y) { return px[std::size_t(y * w + x)]; }
    Color at(int x, int y) const { return px[std::size_t(y * w + x)]; }
    Picture& box(int x, int y, int bw, int bh, Color c = {200, 200, 200, 255}) {
        for (int j = y; j < y + bh; ++j)
            for (int i = x; i < x + bw; ++i) at(i, j) = c;
        return *this;
    }
};
struct Entry {
    std::string name;
    int w, h;         // whole sprite
    int x, y;         // where `kept` starts in it
    Picture kept;
    int scale;
};

constexpr int kGap = 4;  // between sprites; the two pixels next to one repeat its edge
struct File {
    Bytes bytes;
    std::vector<Rect> places;
};

File atlas(const std::vector<Entry>& entries, bool apart = true) {
    using namespace save_fixture;
    int width = 8, height = 8;
    for (const Entry& e : entries) width += e.kept.w + kGap, height = std::max(height, e.kept.h + 8);
    Picture page(width, height);
    File out;
    int x = 4;
    for (const Entry& e : entries) {
        for (int j = -2; j < e.kept.h + 2; ++j)
            for (int i = -2; i < e.kept.w + 2; ++i) {
                const bool inside = i >= 0 && j >= 0 && i < e.kept.w && j < e.kept.h;
                page.at(x + i, 4 + j) = inside || apart ? e.kept.at(std::clamp(i, 0, e.kept.w - 1), std::clamp(j, 0, e.kept.h - 1)) : Color{9, 9, 9, 255};
            }
        out.places.push_back({x, 4, e.kept.w, e.kept.h});
        x += e.kept.w + kGap;
    }

    Bytes strings, structs, fields, headers, data;
    std::vector<std::string> names = {"Image", "name", "texture", "content_scale", "source_width", "source_height", "source_rect", "dest_rect",
                                      "Rectangle", "x", "y", "width", "height"};
    for (const Entry& e : entries) names.push_back(e.name);
    u32(strings, std::uint32_t(names.size()));
    for (const auto& n : names) u32(strings, std::uint32_t(n.size())), strings.insert(strings.end(), n.begin(), n.end());
    u16(structs, 1), u16(structs, 0), u16(structs, 7), u16(structs, 9), u16(structs, 7), u16(structs, 4);
    const int layout[11][3] = {{2, 13, 0}, {3, 1, 2}, {4, 1, 3}, {5, 4, 4}, {6, 4, 6}, {7, 15, 8}, {8, 15, 12}, {10, 4, 0}, {11, 4, 2}, {12, 4, 4}, {13, 4, 6}};
    for (const auto& f : layout) u16(fields, std::uint16_t(f[0])), u16(fields, std::uint16_t(f[1])), u16(fields, std::uint16_t(f[2])), u16(fields, 0);
    const auto object = [&](std::uint16_t type) {
        while ((data.size() + 2) % 4) data.push_back(0);
        u32(headers, std::uint32_t(data.size() << 3));
        u16(data, type);
    };
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        object(0);
        u16(data, std::uint16_t(14 + i)), data.push_back(0), data.push_back(std::uint8_t(e.scale));
        u16(data, std::uint16_t(e.w)), u16(data, std::uint16_t(e.h)), u32(data, std::uint32_t(i * 3 + 1)), u32(data, std::uint32_t(i * 3 + 2));
        for (const Rect& r : {Rect{e.x, e.y, e.kept.w, e.kept.h}, out.places[i]}) {
            object(1);
            for (int v : {r.x, r.y, r.w, r.h}) u16(data, std::uint16_t(v));
        }
    }
    Bytes table = {'S', 'B', 'I', 'N'};
    u32(table, 2);
    chunk(table, "STRU", structs), chunk(table, "FIEL", fields), chunk(table, "OHDR", headers), chunk(table, "DATA", data), chunk(table, "STRS", strings);

    Bytes image;
    u32(image, 0), u32(image, 0), u32(image, 1), u32(image, 500), u32(image, std::uint32_t(table.size()));
    image.insert(image.end(), table.begin(), table.end());
    image.push_back(100), image.push_back(0);
    u32(image, std::uint32_t(page.w)), u32(image, std::uint32_t(page.h)), u32(image, 0), u32(image, std::uint32_t(page.px.size() * 4));
    for (int y = page.h - 1; y >= 0; --y)  // bottom row first
        for (int i = 0; i < page.w; ++i) {
            const Color c = page.at(i, y);
            image.insert(image.end(), {c.r, c.g, c.b, c.a});
        }
    out.bytes = {0xAB, 'I', 'M', '-', 'M', '3', 'G', 0xBB, '\r', '\n', 0x1A, '\n', 0};
    u32(out.bytes, std::uint32_t(image.size() + 5 + 13)), u32(out.bytes, std::uint32_t(image.size() + 5 + 13));
    out.bytes.push_back(10), u32(out.bytes, std::uint32_t(image.size()));
    out.bytes.insert(out.bytes.end(), image.begin(), image.end());
    out.bytes.resize(out.bytes.size() + 4);
    return out;
}

Sprite one(const Bytes& file, const char* name) {
    Atlas a;
    require(ui_atlas::read(file, a), "the atlas can be read");
    const Sprite* s = a.find(name);
    require(s, "and has the sprite");
    return *s;
}
Color page_pixel(const Bytes& file, int x, int y) {
    Atlas a;
    require(ui_atlas::read(file, a), "the atlas can be read");
    const auto* p = &file[a.pages[0].pixels + std::size_t((a.pages[0].h - 1 - y) * a.pages[0].w + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}
// As im::TextureImage works it out: the size of the sprite and the part of it that is drawn, in whole layout units.
Rect drawn(const Sprite& s) { return {s.source.x / s.scale, s.source.y / s.scale, s.source.w / s.scale, s.source.h / s.scale}; }
bool frame(const Sprite& s, int w, int h) { return s.w / s.scale == w && s.h / s.scale == h; }

const Color kLine{120, 190, 255, 255}, kGlow{120, 190, 255, 40};

void test_names() {
    require(ui_atlas::name_of("published/texturepacks_ui/ui_ingame.m3g") == "ui_ingame", "an interface atlas");
    for (const char* other : {"published/texturepacks_ui/wallpaper00.m3g", "published/texturepacks_ui/ui_ingame~2x.m3g", "ui_ingame.m3g",
                              "published/textures/ui_ingame.m3g", "published/texturepacks_ui/ui_ingame", ""})
        require(ui_atlas::name_of(other).empty(), std::string("not one: ") + other);
    require(ui_atlas::double_size_file("ui_ingame") == "published/texturepacks_ui/ui_ingame~2x.m3g", "and its double-size file");
}

void test_exact_double() {
    const File a = atlas({{"icon", 12, 10, 1, 2, Picture(8, 6, kLine), 1}});
    File b = atlas({{"icon", 24, 20, 2, 4, Picture(16, 12, kLine), 2}, {"new one", 8, 8, 0, 0, Picture(8, 8, kLine), 2}});
    const Bytes before = b.bytes;
    int corrected = -1;
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes, &corrected) && corrected == 0 && b.bytes == before, "sprites twice as large stay as they are");
}

void test_other_margins() {
    // The same 10 x 10 picture, once in the middle of 16 x 16, once without the margin.
    const File a = atlas({{"icon", 16, 16, 0, 0, Picture(16, 16, {0, 0, 0, 10}).box(3, 3, 10, 10), 1}});
    File b = atlas({{"icon", 20, 20, 0, 0, Picture(20, 20, {200, 200, 200, 255}), 2}});
    int corrected = 0;
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes, &corrected) && corrected == 1, "a sprite without its margin is corrected");
    const Sprite s = one(b.bytes, "icon");
    require(frame(s, 16, 16) && drawn(s) == Rect{3, 3, 10, 10} && s.dest == b.places[0], "it gets the margin, not another size");
}

void test_other_scale() {
    // Drawn at two thirds of the usual size, as the arrows of the options are.
    const File a = atlas({{"arrow", 60, 57, 0, 0, Picture(60, 57, kGlow).box(6, 6, 48, 45), 1}});
    File b = atlas({{"arrow", 80, 76, 0, 0, Picture(80, 76, kGlow).box(8, 8, 64, 60), 2}});
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    const Sprite s = one(b.bytes, "arrow");
    require(frame(s, 60, 57) && drawn(s) == Rect{0, 0, 60, 57} && s.dest == b.places[0], "it is drawn as large as usual");
}

void test_pieces_meet() {
    // A piece of a frame that is a unit larger has to end where the next one starts.
    const File a = atlas({{"left", 21, 40, 0, 0, Picture(21, 40, kGlow).box(4, 0, 2, 40, kLine), 1}});
    File b = atlas({{"left", 44, 81, 0, 0, Picture(44, 81, kGlow).box(8, 0, 4, 81, kLine), 2}});
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    const Sprite s = one(b.bytes, "left");
    require(frame(s, 21, 40) && drawn(s) == Rect{0, 0, 21, 40}, "edge goes to edge");
}

void test_margin_outside() {
    // The larger margin of the ~2x sprite would start left of and above the sprite.
    const File a = atlas({{"gun", 20, 20, 0, 0, Picture(20, 20).box(1, 1, 18, 18), 1}});
    File b = atlas({{"gun", 60, 60, 0, 0, Picture(60, 60, kGlow).box(12, 12, 36, 36), 2}});
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    const Sprite s = one(b.bytes, "gun");
    const Rect page = b.places[0];
    require(frame(s, 20, 20) && s.source.x == 0 && s.source.y == 0, "the table has no numbers below zero");
    require(s.dest.x - page.x == 10 && s.dest.y - page.y == 10 && s.dest.x + s.dest.w == page.x + page.w, "that much margin is left out");
    require(drawn(s) == Rect{0, 0, 25, 25}, "and the picture keeps its size and place");
}

void test_odd_edges() {
    const auto ipad = [](bool apart) { return atlas({{"box", 40, 40, 7, 6, Picture(27, 27, kLine), 2}}, apart); };
    const File a = atlas({{"box", 20, 20, 3, 3, Picture(14, 14, kLine), 1}});
    File b = ipad(true);
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    Sprite s = one(b.bytes, "box");
    const Rect page = b.places[0];
    require(s.source == Rect{6, 6, 28, 28}, "a part that starts in the middle of a unit takes in the pixel beside it");
    require(s.dest == Rect{page.x - 1, page.y, 28, 28}, "on the page too");
    b = ipad(false);
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    s = one(b.bytes, "box");
    require(s.source == Rect{7, 6, 27, 27} && s.dest == b.places[0], "but never a pixel of another sprite");
}

void test_strips() {
    const File a = atlas({{"strip", 1, 30, 0, 0, Picture(1, 30, kGlow).box(0, 7, 1, 1, kLine).box(0, 26, 1, 1, kLine), 1}});
    for (int beside : {-1, 0, 1}) {  // pixels the lines are off
        File b = atlas({{"strip", 2, 60, 0, 4, Picture(2, 52, kGlow).box(0, 10 + beside, 2, 2, kLine).box(0, 48 + beside, 2, 2, kLine), 2}});
        require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
        const Sprite s = one(b.bytes, "strip");
        int first = 0;  // where the first line is in the sprite, in pixels
        while (page_pixel(b.bytes, s.dest.x, s.dest.y + first).a != 255) ++first;
        require(s.source.y + first == 14, "the lines of a strip are where the corners have them");
        require(s.source.y % 2 == 0 && s.source.h % 2 == 0 && s.source.h == s.dest.h && s.source.y + s.source.h <= 60, "in whole units");
    }
}

void test_usual_look() {
    const Color faint{50, 100, 150, 100}, bright{100, 200, 255, 255};
    const File a = atlas({{"bar", 6, 8, 0, 0, Picture(6, 8, faint).box(0, 0, 6, 4, kGlow), 1}, {"icon", 8, 8, 0, 0, Picture(8, 8, kLine), 1}});
    File b = atlas({{"bar", 12, 16, 0, 0, Picture(12, 16, bright), 2}, {"icon", 16, 16, 0, 0, Picture(16, 16, bright), 2}});
    require(ui_atlas::use_sizes_of(a.bytes, b.bytes), "accepted");
    const Rect bar = b.places[0], icon = b.places[1];
    require(page_pixel(b.bytes, bar.x, bar.y).a == kGlow.a && page_pixel(b.bytes, bar.x + 11, bar.y + 15).a == faint.a, "a redrawn sprite keeps its usual look");
    require(page_pixel(b.bytes, bar.x + 13, bar.y + 15).a == faint.a, "also where its edge is repeated");
    require(page_pixel(b.bytes, icon.x, icon.y).g == bright.g, "one that only has other shades does not");

    const File red = atlas({{"shade", 1, 40, 0, 0, Picture(1, 40, {110, 8, 8, 90}), 1}});
    File black = atlas({{"shade", 2, 80, 0, 0, Picture(2, 80, {15, 0, 0, 80}), 2}});
    require(ui_atlas::use_sizes_of(red.bytes, black.bytes), "accepted");
    require(page_pixel(black.bytes, black.places[0].x + 1, black.places[0].y + 79).r == 110, "nor does its colour change");
}

void test_table_hash() {
    const File a = atlas({{"icon", 16, 16, 0, 0, Picture(16, 16, {0, 0, 0, 10}).box(3, 3, 10, 10), 1}});
    File b = atlas({{"icon", 20, 20, 0, 0, Picture(20, 20, {200, 200, 200, 255}), 2}});
    ui_atlas::use_sizes_of(a.bytes, b.bytes);
    const auto at = std::search(b.bytes.begin(), b.bytes.end(), std::begin("DATA"), std::begin("DATA") + 4) - b.bytes.begin();
    const auto get = [&](std::ptrdiff_t p) { std::uint32_t v; std::memcpy(&v, &b.bytes[std::size_t(p)], 4); return v; };
    std::uint32_t hash = 0x811c9dc5u;
    for (std::uint32_t i = 0; i < get(at + 4); ++i) hash = (hash * 0x01000193u) ^ b.bytes[std::size_t(at) + 12 + i];
    require(hash == get(at + 8), "the table's checksum is right again");
}

void test_refused() {
    const File a = atlas({{"icon", 8, 8, 0, 0, Picture(8, 8, kLine), 1}, {"only here", 8, 8, 0, 0, Picture(8, 8, kLine), 1}});
    File b = atlas({{"icon", 20, 20, 0, 0, Picture(20, 20, kLine), 2}});
    const Bytes before = b.bytes;
    require(!ui_atlas::use_sizes_of(a.bytes, b.bytes) && b.bytes == before, "a file without one of the sprites cannot be used");
    Bytes empty;
    require(!ui_atlas::use_sizes_of(a.bytes, empty) && !ui_atlas::use_sizes_of(empty, b.bytes), "nor can an empty one");
}

void test_damaged() {
    const File a = atlas({{"icon", 16, 16, 0, 0, Picture(16, 16, kGlow).box(3, 3, 10, 10), 1}, {"strip", 1, 9, 0, 0, Picture(1, 9, kLine), 1}});
    const File b = atlas({{"icon", 20, 20, 0, 0, Picture(20, 20, kLine), 2}, {"strip", 2, 18, 0, 1, Picture(2, 17, kLine), 2}});
    for (std::size_t n = 0; n < b.bytes.size(); n += n < 900 ? 1 : 97) {
        Bytes cut(b.bytes.begin(), b.bytes.begin() + std::ptrdiff_t(n));
        require(!ui_atlas::use_sizes_of(a.bytes, cut), "a cut file is refused");
    }
    std::mt19937 random(7);
    const std::size_t table = std::min<std::size_t>(b.bytes.size(), 760);
    for (int i = 0; i < 40000; ++i) {  // whatever is in the table, nothing outside the file is read or written
        Bytes once = a.bytes, twice = b.bytes;
        for (int k = 0; k < 3; ++k) (i % 2 ? once : twice)[12 + random() % (table - 12)] = std::uint8_t(random());
        const std::size_t size = twice.size();
        ui_atlas::use_sizes_of(once, twice);
        require(twice.size() == size, "and its size never changes");
    }
}

}  // namespace

int main() {
    try {
        test_names();
        test_exact_double();
        test_other_margins();
        test_other_scale();
        test_pieces_meet();
        test_margin_outside();
        test_odd_edges();
        test_strips();
        test_usual_look();
        test_table_hash();
        test_refused();
        test_damaged();
        std::cout << "ui_atlas_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
