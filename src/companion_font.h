// Reads a TrueType font and draws its characters as coverage bitmaps, for the companion window. It uses the
// game's own font from the player's files, so nothing needs to be shipped. No hinting or kerning.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace companion {

struct GlyphBitmap {
    int w = 0, h = 0;
    int left = 0, top = 0;           // from the pen position on the baseline; top counts upwards
    std::vector<std::uint8_t> alpha;  // w * h, row by row from the top
};

class Font {
public:
    // False if this is not a usable TrueType font; the object then has no characters.
    bool load(std::vector<std::uint8_t> file);
    bool loaded() const { return units_per_em_ > 0; }
    bool has(char32_t c) const { return glyph_index(c) != 0; }
    float advance(char32_t c, float em_px) const;  // for a font size of em_px pixels per em
    GlyphBitmap render(char32_t c, float em_px) const;

private:
    struct Point {
        float x, y;
    };
    using Segment = std::vector<Point>;  // a closed contour, flattened to straight lines
    struct Table {
        std::size_t offset = 0, size = 0;
    };

    std::uint8_t u8(std::size_t at) const { return at < data_.size() ? data_[at] : std::uint8_t(0); }
    std::uint16_t u16(std::size_t at) const { return std::uint16_t(u8(at) << 8 | u8(at + 1)); }
    std::int16_t s16(std::size_t at) const { return std::int16_t(u16(at)); }
    std::uint32_t u32(std::size_t at) const { return std::uint32_t(u16(at)) << 16 | u16(at + 2); }
    Table table(const char* tag) const;
    int glyph_index(char32_t c) const;
    void outline(int glyph, float scale, int depth, std::vector<Segment>& out) const;

    std::vector<std::uint8_t> data_;
    Table glyf_, loca_, hmtx_;
    std::size_t cmap_ = 0;  // the format 4 (Basic Multilingual Plane) subtable
    int units_per_em_ = 0, glyph_count_ = 0, metric_count_ = 0;
    bool long_loca_ = false;
};

}  // namespace companion
