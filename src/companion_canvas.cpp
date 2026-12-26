#include "companion_canvas.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "host_file.h"
#include "log.h"

namespace companion {
namespace {

constexpr float kMaxDetailPixels = 2560.0f * 1600.0f;  // larger windows are drawn at their own size
constexpr float kPi = 3.14159265f;

std::vector<std::uint8_t> read_file(const std::string& path) {
    std::vector<std::uint8_t> out;
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return out;
    std::uint8_t buffer[65536];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) out.insert(out.end(), buffer, buffer + n);
    std::fclose(f);
    return out;
}

char32_t next_char(std::string_view s, std::size_t& i) {
    const auto byte = [&](std::size_t k) { return k < s.size() ? static_cast<unsigned char>(s[k]) : 0u; };
    const unsigned a = byte(i++);
    if (a < 0x80) return a;
    if (a < 0xe0) return char32_t((a & 0x1f) << 6 | (byte(i++) & 0x3f));
    const unsigned b = byte(i++), c = byte(i++);
    return char32_t((a & 0x0f) << 12 | (b & 0x3f) << 6 | (c & 0x3f));
}

bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }

}  // namespace

void Canvas::load_font(const std::string& assets_dir) {
    if (!font_.load(read_file(assets_dir + "/published/fonts/RussellSquare.ttf"))) {
        LOGW("companion: the game's font is missing or unreadable; the window will have no text");
    }
}

void Canvas::attach(SDL_Renderer* renderer) { renderer_ = renderer; }

void Canvas::drop_textures() {
    if (target_) SDL_DestroyTexture(target_);
    if (atlas_) SDL_DestroyTexture(atlas_);
    target_ = atlas_ = nullptr;
    target_w_ = target_h_ = 0;
    glyphs_.clear();
}

void Canvas::detach() {
    drop_textures();
    renderer_ = nullptr;
}

void Canvas::begin(Color background) {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer_, &w, &h);
    width_ = float(w), height_ = float(h);
    SDL_RendererInfo info{};
    SDL_GetRendererInfo(renderer_, &info);
    const bool can_scale = (info.flags & SDL_RENDERER_TARGETTEXTURE) && !(info.flags & SDL_RENDERER_SOFTWARE);
    detail_ = can_scale && width_ * height_ <= kMaxDetailPixels ? 2.0f : 1.0f;
    const int tw = w * int(detail_), th = h * int(detail_);
    if (target_ && (tw != target_w_ || th != target_h_ || detail_ == 1.0f)) {
        SDL_DestroyTexture(target_);
        target_ = nullptr;
    }
    if (detail_ > 1.0f && !target_) {
        target_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, tw, th);
        target_w_ = tw, target_h_ = th;
        if (target_) SDL_SetTextureScaleMode(target_, SDL_ScaleModeLinear);
        else detail_ = 1.0f;
    }
    SDL_SetRenderTarget(renderer_, target_);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, background.r, background.g, background.b, 255);
    SDL_RenderClear(renderer_);
    set_view({}, 1.0f);
}

void Canvas::end() {
    if (!target_) return;
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetTextureBlendMode(target_, SDL_BLENDMODE_NONE);
    SDL_RenderCopy(renderer_, target_, nullptr, nullptr);
}

Vec Canvas::to_target(Vec p) const {
    const Vec w = to_window(p);
    return {w.x * detail_, w.y * detail_};
}

void Canvas::triangles(const std::vector<Vec>& points, const std::vector<Color>& colors) {
    std::vector<SDL_Vertex> v(points.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        const Color& c = colors[colors.size() == 1 ? 0 : i];
        v[i] = {{points[i].x, points[i].y}, {c.r, c.g, c.b, c.a}, {0, 0}};
    }
    if (!v.empty()) SDL_RenderGeometry(renderer_, nullptr, v.data(), int(v.size()), nullptr, 0);
}

void Canvas::polygon(const std::vector<Vec>& convex, Color color) {
    std::vector<Vec> t;
    for (std::size_t i = 2; i < convex.size(); ++i) {
        for (const Vec& p : {convex[0], convex[i - 1], convex[i]}) t.push_back(to_target(p));
    }
    triangles(t, {color});
}

void Canvas::fill(const std::vector<Vec>& corners, Color color) {
    std::vector<Vec> t(corners.size());
    std::transform(corners.begin(), corners.end(), t.begin(), [this](Vec p) { return to_target(p); });
    triangles(t, {color});
}

void Canvas::fan(Vec tip, const std::vector<Vec>& rim, Color at_tip, Color at_rim) {
    std::vector<Vec> t;
    std::vector<Color> c;
    for (std::size_t i = 1; i < rim.size(); ++i) {
        for (const Vec& p : {tip, rim[i - 1], rim[i]}) t.push_back(to_target(p));
        for (const Color& k : {at_tip, at_rim, at_rim}) c.push_back(k);
    }
    triangles(t, c);
}

void Canvas::rect(float x, float y, float w, float h, Color color) {
    polygon({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}, color);
}

void Canvas::line(Vec a, Vec b, float width, Color color) {
    const float dx = b.x - a.x, dy = b.y - a.y, length = std::hypot(dx, dy);
    if (length <= 0.0f) return;
    // Never thinner than a window pixel, and long enough to close the corner to the next line.
    const float half = std::max(width, 1.0f / scale_) * 0.5f;
    const float ux = dx / length * half, uy = dy / length * half, e = 0.4f;
    polygon({{a.x - uy - ux * e, a.y + ux - uy * e}, {b.x - uy + ux * e, b.y + ux + uy * e},
             {b.x + uy + ux * e, b.y - ux + uy * e}, {a.x + uy - ux * e, a.y - ux - uy * e}}, color);
}

void Canvas::outline(const std::vector<Vec>& points, float width, Color color, bool closed) {
    for (std::size_t i = 0; i + (closed ? 0 : 1) < points.size(); ++i) line(points[i], points[(i + 1) % points.size()], width, color);
}

void Canvas::arc(Vec center, float radius, float width, float from_deg, float to_deg, Color color) {
    if (to_deg <= from_deg) return;
    const int steps = std::max(1, int((to_deg - from_deg) / 4.0f));
    const auto at = [&](float r, int i) {
        const float a = (from_deg + (to_deg - from_deg) * float(i) / float(steps)) * kPi / 180.0f;
        return to_target({center.x + r * std::cos(a), center.y + r * std::sin(a)});
    };
    const float inner = radius - width * 0.5f, outer = radius + width * 0.5f;
    std::vector<Vec> t;
    for (int i = 0; i < steps; ++i) {
        const Vec a = at(inner, i), b = at(outer, i), c = at(outer, i + 1), d = at(inner, i + 1);
        for (const Vec& p : {a, b, c, a, c, d}) t.push_back(p);
    }
    triangles(t, {color});
}

void Canvas::glow(const std::vector<Vec>& convex, float reach, Color color) {
    Vec center;
    float extent = 0.0f;
    for (const Vec& p : convex) center.x += p.x / float(convex.size()), center.y += p.y / float(convex.size());
    for (const Vec& p : convex) extent = std::max(extent, std::hypot(p.x - center.x, p.y - center.y));
    if (extent <= 0.0f) return;
    const float grow = (extent + reach) / extent;
    const auto away = [&](const Vec& p) { return to_target({center.x + (p.x - center.x) * grow, center.y + (p.y - center.y) * grow}); };
    std::vector<Vec> t;
    std::vector<Color> c;
    const Color clear = color.faded(0.0f);
    for (std::size_t i = 0; i < convex.size(); ++i) {
        const Vec a = to_target(convex[i]), b = to_target(convex[(i + 1) % convex.size()]);
        const Vec a2 = away(convex[i]), b2 = away(convex[(i + 1) % convex.size()]);
        for (const Vec& p : {a, a2, b2, a, b2, b}) t.push_back(p);
        for (const Color& k : {color, clear, clear, color, clear, color}) c.push_back(k);
    }
    triangles(t, c);
}

float Canvas::advance(char32_t c, float size, bool equal_digits) const {
    return font_.advance(equal_digits && is_digit(c) ? U'0' : c, size);
}

float Canvas::text_width(float size, std::string_view s, bool equal_digits) const {
    float w = 0.0f;
    for (std::size_t i = 0; i < s.size();) w += advance(next_char(s, i), size, equal_digits);
    return w;
}

const Canvas::Glyph* Canvas::glyph(char32_t c, int em_px) {
    const std::pair key{c, em_px};
    if (const auto it = glyphs_.find(key); it != glyphs_.end()) return &it->second;
    if (!atlas_) {
        SDL_RendererInfo info{};
        SDL_GetRendererInfo(renderer_, &info);
        atlas_size_ = info.max_texture_width > 0 ? std::min(2048, info.max_texture_width) : 2048;
        atlas_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlas_size_, atlas_size_);
        if (!atlas_) return nullptr;
        SDL_SetTextureBlendMode(atlas_, SDL_BLENDMODE_BLEND);
        shelf_x_ = shelf_y_ = shelf_h_ = 0;
    }
    const GlyphBitmap bitmap = font_.render(c, float(em_px));
    Glyph g{0, 0, bitmap.w, bitmap.h, bitmap.left, bitmap.top};
    if (g.w > 0) {
        if (g.w + 2 > atlas_size_ || g.h + 2 > atlas_size_) return nullptr;
        if (shelf_x_ + g.w + 1 > atlas_size_) shelf_x_ = 0, shelf_y_ += shelf_h_, shelf_h_ = 0;
        if (shelf_y_ + g.h + 1 > atlas_size_) {  // full, e.g. after resizing the window: start again
            glyphs_.clear();
            shelf_x_ = shelf_y_ = shelf_h_ = 0;
        }
        g.x = shelf_x_, g.y = shelf_y_;
        shelf_x_ += g.w + 1;
        shelf_h_ = std::max(shelf_h_, g.h + 1);
        std::vector<std::uint8_t> rgba(std::size_t(g.w) * std::size_t(g.h) * 4, 255);
        for (std::size_t i = 0; i < bitmap.alpha.size(); ++i) rgba[i * 4 + 3] = bitmap.alpha[i];
        const SDL_Rect area{g.x, g.y, g.w, g.h};
        SDL_UpdateTexture(atlas_, &area, rgba.data(), g.w * 4);
    }
    return &glyphs_.emplace(key, g).first->second;
}

void Canvas::text(float x, float y, float size, std::string_view s, Color color, Align align, bool equal_digits) {
    if (align != Align::left) x -= text_width(size, s, equal_digits) * (align == Align::center ? 0.5f : 1.0f);
    const int em_px = std::max(1, int(std::lround(size * scale_ * detail_)));
    for (std::size_t i = 0; i < s.size();) {
        const char32_t c = next_char(s, i);
        const float slot = advance(c, size, equal_digits), own = font_.advance(c, size);
        if (const Glyph* g = glyph(c, em_px); g && g->w > 0) {
            const Vec pen = to_target({x + (slot - own) * 0.5f, y});
            const SDL_Rect from{g->x, g->y, g->w, g->h};
            const SDL_FRect to{std::round(pen.x) + float(g->left), std::round(pen.y) - float(g->top), float(g->w), float(g->h)};
            SDL_SetTextureColorMod(atlas_, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(atlas_, color.a);
            SDL_RenderCopyF(renderer_, atlas_, &from, &to);
        }
        x += slot;
    }
}

std::vector<std::string> Canvas::wrap(float size, std::string_view s, float max_width, std::size_t max_lines) const {
    std::vector<std::string> lines;
    std::string line;
    std::size_t last_space = std::string::npos;  // in `line`
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t from = i;
        const char32_t c = next_char(s, i);
        if (c == U' ' && line.empty()) continue;
        if (c == U' ') last_space = line.size();
        line.append(s.substr(from, i - from));
        if (c == U' ' || text_width(size, line) <= max_width) continue;
        // Break at the last space, or before this character in languages without spaces.
        const std::size_t cut = last_space != std::string::npos ? last_space : line.size() - (i - from);
        if (cut == 0) continue;
        std::string rest = line.substr(last_space != std::string::npos ? cut + 1 : cut);
        lines.push_back(line.substr(0, cut));
        line = std::move(rest);
        last_space = std::string::npos;
        if (lines.size() == max_lines) {
            lines.back() += "...";
            return lines;
        }
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

}  // namespace companion
