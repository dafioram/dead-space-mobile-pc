// Draws smooth shapes and text over the game's finished frame, for menus of the port's own. Works on every OpenGL the port
// runs on: with a small shader where there is one in use (the Native renderer, macOS), otherwise with fixed-function
// OpenGL (the Legacy renderer). All state it touches is put back. Main thread only.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "companion_font.h"

namespace ui {

struct Point {
    float x = 0, y = 0;
};
struct Color {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    Color faded(float f) const { return {r, g, b, static_cast<std::uint8_t>(float(a) * f)}; }
};
enum class Align { left, center, right };

class Painter {
public:
    void load_fonts(const std::string& assets_dir);  // the game's own
    bool has_text() const { return fonts_[0].loaded(); }

    // One picture: begin, draw, end. Pixels of the game's frame, from its top left corner.
    void begin(int width, int height);
    void end();

    void polygon(const std::vector<Point>& convex, Color color) { polygon(convex, color, color); }
    void polygon(const std::vector<Point>& convex, Color top, Color bottom);  // smooth edges; colour from top to bottom
    void rect(float x, float y, float w, float h, Color color);               // on whole pixels: sharp edges
    void line(Point a, Point b, float width, Color color);
    void outline(const std::vector<Point>& points, float width, Color color);
    // Only what is inside is drawn, until the next call; w = 0 lifts it.
    void clip(float x, float y, float w, float h);

    // `y` is the baseline. Characters the first font does not have come from the game's other ones.
    void text(float x, float y, float size, std::string_view utf8, Color color, Align align = Align::left);
    float text_width(float size, std::string_view utf8);

private:
    struct Vertex {
        float x, y, u, v;
        std::uint8_t r, g, b, a;
    };
    struct Glyph {
        int x = 0, y = 0, w = 0, h = 0, left = 0, top = 0;
    };
    struct Batch {
        std::size_t first = 0;
        std::array<int, 4> clip{};
    };

    int font_for(char32_t c);
    const Glyph* glyph(char32_t c, int em_px);
    void new_atlas();
    void triangle(Vertex a, Vertex b, Vertex c);
    Vertex plain(Point p, Color c) const;
    void flush();
    bool prepare_shader();
    void draw_with_shader();
    void draw_fixed_function();
    void upload();
    void mark_changed(int x, int y, int w, int h);

    std::string assets_;
    std::array<companion::Font, 3> fonts_;  // western; Chinese and Korean; Japanese
    std::array<bool, 3> tried_{};
    std::map<char32_t, int> font_of_;

    int width_ = 0, height_ = 0;
    std::vector<Vertex> vertices_;
    std::vector<Batch> batches_;

    std::map<std::pair<char32_t, int>, Glyph> glyphs_;  // by character and size
    std::vector<std::uint8_t> atlas_;                   // coverage; its first pixels are solid, for shapes
    int shelf_x_ = 0, shelf_y_ = 0, shelf_h_ = 0;
    std::array<int, 4> changed_{};  // the part of it that OpenGL does not have yet: left, top, right, bottom
    unsigned texture_ = 0, program_ = 0, vao_ = 0, buffer_ = 0;
    int u_scale_ = -1, u_atlas_ = -1;
    bool shader_failed_ = false;
};

}  // namespace ui
