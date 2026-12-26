// Smooth shapes and text on an SDL_Renderer, for the companion window.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "companion_font.h"

struct SDL_Renderer;
struct SDL_Texture;

namespace companion {

struct Vec {
    float x = 0, y = 0;
};
struct Color {
    unsigned char r = 0, g = 0, b = 0, a = 255;
    Color faded(float f) const { return {r, g, b, static_cast<unsigned char>(float(a) * f)}; }
};
enum class Align { left, center, right };

class Canvas {
public:
    void load_font(const std::string& assets_dir);  // the game's own
    void attach(SDL_Renderer* renderer);
    void detach();        // before the renderer is destroyed
    void drop_textures();  // the graphics device was reset

    // One picture: begin, draw, end. end() leaves it in the renderer's back buffer.
    void begin(Color background);
    void end();
    float width() const { return width_; }  // of the window, in pixels
    float height() const { return height_; }

    // Drawing coordinates: `origin` is where (0, 0) lands in window pixels.
    void set_view(Vec origin, float scale) { origin_ = origin, scale_ = scale; }
    Vec to_window(Vec p) const { return {origin_.x + p.x * scale_, origin_.y + p.y * scale_}; }

    void polygon(const std::vector<Vec>& convex, Color color);
    void fill(const std::vector<Vec>& corners, Color color);  // many triangles at once, three points each
    void fan(Vec tip, const std::vector<Vec>& rim, Color at_tip, Color at_rim);
    void rect(float x, float y, float w, float h, Color color);
    void line(Vec a, Vec b, float width, Color color);
    void outline(const std::vector<Vec>& points, float width, Color color, bool closed = true);
    void arc(Vec center, float radius, float width, float from_deg, float to_deg, Color color);  // clockwise, 0 = right
    void glow(const std::vector<Vec>& convex, float reach, Color color);

    // `y` is the baseline. Numbers that change use equal digit widths so that they do not jitter.
    void text(float x, float y, float size, std::string_view utf8, Color color, Align align = Align::left,
              bool equal_digits = false);
    float text_width(float size, std::string_view utf8, bool equal_digits = false) const;
    std::vector<std::string> wrap(float size, std::string_view utf8, float max_width, std::size_t max_lines) const;

private:
    struct Glyph {
        int x = 0, y = 0, w = 0, h = 0, left = 0, top = 0;
    };
    float advance(char32_t c, float size, bool equal_digits) const;
    const Glyph* glyph(char32_t c, int em_px);
    Vec to_target(Vec p) const;
    void triangles(const std::vector<Vec>& target_points, const std::vector<Color>& colors);

    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* target_ = nullptr;  // twice the window's size, scaled down for smooth edges
    SDL_Texture* atlas_ = nullptr;
    int target_w_ = 0, target_h_ = 0;
    int atlas_size_ = 0, shelf_x_ = 0, shelf_y_ = 0, shelf_h_ = 0;
    std::map<std::pair<char32_t, int>, Glyph> glyphs_;  // by character and size
    float width_ = 0, height_ = 0, detail_ = 1;
    Vec origin_;
    float scale_ = 1;

    Font font_;
};

}  // namespace companion
