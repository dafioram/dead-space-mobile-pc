#include "ui_painter.h"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "hle/gles.h"
#include "host_file.h"
#include "log.h"
#include "render/core_profile.h"
#include "render/native.h"
#include "ui_text.h"

#ifndef APIENTRY
#define APIENTRY
#endif

namespace ui {
namespace {

constexpr int kAtlasSide = 2048;
constexpr const char* kFontFiles[] = {"RussellSquare.ttf", "Ascender_Uni.ttf", "hirakakupron-w3.otf"};

constexpr const char* kVertexShader = R"(#version 130
in vec2 a_position;
in vec2 a_texture;
in vec4 a_color;
uniform vec2 u_scale;
out vec2 v_texture;
out vec4 v_color;
void main() {
    gl_Position = vec4(a_position.x * u_scale.x - 1.0, 1.0 - a_position.y * u_scale.y, 0.0, 1.0);
    v_texture = a_texture;
    v_color = a_color;
}
)";
constexpr const char* kFragmentShader = R"(#version 130
in vec2 v_texture;
in vec4 v_color;
uniform sampler2D u_atlas;
out vec4 o_color;
void main() {
    o_color = vec4(v_color.rgb, v_color.a * texture(u_atlas, v_texture).a);
}
)";

// Entry points beyond OpenGL 1.1. Those a path cannot do without are checked before it is used.
struct Gl {
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLBINDATTRIBLOCATIONPROC BindAttribLocation = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
    PFNGLUNIFORM1IPROC Uniform1i = nullptr;
    PFNGLUNIFORM2FPROC Uniform2f = nullptr;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLGENBUFFERSPROC GenBuffers = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBUFFERDATAPROC BufferData = nullptr;
    PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLDRAWBUFFERSPROC DrawBuffers = nullptr;
    PFNGLBLENDFUNCSEPARATEPROC BlendFuncSeparate = nullptr;
    PFNGLBLENDEQUATIONSEPARATEPROC BlendEquationSeparate = nullptr;
    PFNGLBINDSAMPLERPROC BindSampler = nullptr;  // OpenGL 3.3; without it there are no sampler objects to get in the way
    bool loaded = false;

    void load() {
        if (std::exchange(loaded, true)) return;
        const auto get = [](auto& fp, const char* name) { fp = reinterpret_cast<std::decay_t<decltype(fp)>>(SDL_GL_GetProcAddress(name)); };
#define UI_GL(name) get(name, "gl" #name)
        UI_GL(CreateShader); UI_GL(ShaderSource); UI_GL(CompileShader); UI_GL(GetShaderiv); UI_GL(GetShaderInfoLog);
        UI_GL(DeleteShader); UI_GL(CreateProgram); UI_GL(AttachShader); UI_GL(BindAttribLocation); UI_GL(LinkProgram);
        UI_GL(GetProgramiv); UI_GL(UseProgram); UI_GL(GetUniformLocation); UI_GL(Uniform1i); UI_GL(Uniform2f);
        UI_GL(EnableVertexAttribArray); UI_GL(VertexAttribPointer); UI_GL(GenVertexArrays); UI_GL(BindVertexArray);
        UI_GL(GenBuffers); UI_GL(BindBuffer); UI_GL(BufferData); UI_GL(ActiveTexture); UI_GL(BindFramebuffer);
        UI_GL(DrawBuffers); UI_GL(BlendFuncSeparate); UI_GL(BlendEquationSeparate);
#undef UI_GL
        int major = 0, minor = 0;
        if (const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION))) (void)std::sscanf(version, "%d.%d", &major, &minor);
        if (major * 10 + minor >= 33) get(BindSampler, "glBindSampler");  // (drivers also name functions they do not have)
    }
    bool shaders() const {
        return CreateShader && ShaderSource && CompileShader && GetShaderiv && GetShaderInfoLog && DeleteShader && CreateProgram &&
               AttachShader && BindAttribLocation && LinkProgram && GetProgramiv && UseProgram && GetUniformLocation && Uniform1i &&
               Uniform2f && EnableVertexAttribArray && VertexAttribPointer && GenVertexArrays && BindVertexArray && GenBuffers &&
               BindBuffer && BufferData && ActiveTexture && BindFramebuffer && BlendFuncSeparate && BlendEquationSeparate;
    }
};
Gl gl;

GLint get_int(GLenum what) {
    GLint v = 0;
    glGetIntegerv(what, &v);
    return v;
}
void enable(GLenum what, bool on) { on ? glEnable(what) : glDisable(what); }

std::vector<std::uint8_t> read_file(const std::string& path) {
    std::vector<std::uint8_t> out;
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return out;
    std::uint8_t buffer[65536];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) out.insert(out.end(), buffer, buffer + n);
    std::fclose(f);
    return out;
}

}  // namespace

// ---------------------------------------------------------------- text
void Painter::load_fonts(const std::string& assets_dir) {
    assets_ = assets_dir;
    tried_[0] = true;
    if (!fonts_[0].load(read_file(assets_ + "/published/fonts/" + kFontFiles[0]))) LOGW("menus: the game's font is missing or unreadable");
}

int Painter::font_for(char32_t c) {
    if (fonts_[0].has(c)) return 0;
    if (const auto it = font_of_.find(c); it != font_of_.end()) return it->second;
    int found = 0;
    for (int i = 1; i < int(fonts_.size()) && !found; i++) {  // (large files: only when something needs them)
        auto& font = fonts_[std::size_t(i)];
        if (!std::exchange(tried_[std::size_t(i)], true) && !font.load(read_file(assets_ + "/published/fonts/" + kFontFiles[i])))
            LOGW("menus: %s is missing or unreadable", kFontFiles[i]);
        if (font.has(c)) found = i;
    }
    return font_of_[c] = found;
}

float Painter::text_width(float size, std::string_view s) {
    float w = 0;
    for (std::size_t i = 0; i < s.size();) {
        const char32_t c = next_char(s, i);
        w += fonts_[std::size_t(font_for(c))].advance(c, size);
    }
    return w;
}

const Painter::Glyph* Painter::glyph(char32_t c, int em_px) {
    const std::pair key{c, em_px};
    if (const auto it = glyphs_.find(key); it != glyphs_.end()) return &it->second;
    const companion::GlyphBitmap bitmap = fonts_[std::size_t(font_for(c))].render(c, float(em_px));
    Glyph g{0, 0, bitmap.w, bitmap.h, bitmap.left, bitmap.top};
    if (g.w > 0) {
        if (g.w + 1 > kAtlasSide || g.h + 1 > kAtlasSide) return nullptr;
        if (shelf_x_ + g.w + 1 > kAtlasSide) shelf_x_ = 0, shelf_y_ += shelf_h_, shelf_h_ = 0;
        if (shelf_y_ + g.h + 1 > kAtlasSide) {  // full, e.g. after many sizes: start again
            flush();                            // (what is drawn so far needs the old one)
            new_atlas();
        }
        g.x = shelf_x_, g.y = shelf_y_;
        shelf_x_ += g.w + 1;
        shelf_h_ = std::max(shelf_h_, g.h + 1);
        for (int y = 0; y < g.h; y++)
            std::copy_n(&bitmap.alpha[std::size_t(y) * std::size_t(g.w)], g.w, &atlas_[std::size_t(g.y + y) * kAtlasSide + std::size_t(g.x)]);
        mark_changed(g.x, g.y, g.w, g.h);
    }
    return &glyphs_.emplace(key, g).first->second;
}

void Painter::new_atlas() {
    glyphs_.clear();
    atlas_.assign(std::size_t(kAtlasSide) * kAtlasSide, 0);
    for (int y = 0; y < 4; y++) std::fill_n(&atlas_[std::size_t(y) * kAtlasSide], 4, std::uint8_t(255));
    shelf_x_ = 5, shelf_y_ = 0, shelf_h_ = 5;
    mark_changed(0, 0, kAtlasSide, kAtlasSide);
}

void Painter::mark_changed(int x, int y, int w, int h) {
    auto& [left, top, right, bottom] = changed_;
    if (right <= left) changed_ = {x, y, x + w, y + h};
    else changed_ = {std::min(left, x), std::min(top, y), std::max(right, x + w), std::max(bottom, y + h)};
}

void Painter::text(float x, float y, float size, std::string_view s, Color color, Align align) {
    if (align != Align::left) x -= text_width(size, s) * (align == Align::center ? 0.5f : 1.0f);
    const int em_px = std::max(1, int(std::lround(size)));
    for (std::size_t i = 0; i < s.size();) {
        const char32_t c = next_char(s, i);
        if (const Glyph* g = glyph(c, em_px); g && g->w > 0) {
            const float x0 = std::round(x) + float(g->left), y0 = std::round(y) - float(g->top), x1 = x0 + float(g->w), y1 = y0 + float(g->h);
            const float k = 1.0f / kAtlasSide, u0 = float(g->x) * k, v0 = float(g->y) * k, u1 = float(g->x + g->w) * k, v1 = float(g->y + g->h) * k;
            const Vertex a{x0, y0, u0, v0, color.r, color.g, color.b, color.a}, b{x1, y0, u1, v0, color.r, color.g, color.b, color.a},
                d{x0, y1, u0, v1, color.r, color.g, color.b, color.a}, e{x1, y1, u1, v1, color.r, color.g, color.b, color.a};
            triangle(a, b, e);
            triangle(a, e, d);
        }
        x += fonts_[std::size_t(font_for(c))].advance(c, size);
    }
}

// ---------------------------------------------------------------- shapes
Painter::Vertex Painter::plain(Point p, Color c) const {
    constexpr float kSolid = 2.0f / kAtlasSide;
    return {p.x, p.y, kSolid, kSolid, c.r, c.g, c.b, c.a};
}

void Painter::triangle(Vertex a, Vertex b, Vertex c) { vertices_.insert(vertices_.end(), {a, b, c}); }

void Painter::rect(float x, float y, float w, float h, Color color) {
    const float x0 = std::round(x), y0 = std::round(y), x1 = std::round(x + w), y1 = std::round(y + h);
    triangle(plain({x0, y0}, color), plain({x1, y0}, color), plain({x1, y1}, color));
    triangle(plain({x0, y0}, color), plain({x1, y1}, color), plain({x0, y1}, color));
}

void Painter::polygon(const std::vector<Point>& p, Color top, Color bottom) {
    const std::size_t n = p.size();
    if (n < 3) return;
    float area = 0, y0 = p[0].y, y1 = p[0].y;
    for (std::size_t i = 0; i < n; i++) {
        const Point &a = p[i], &b = p[(i + 1) % n];
        area += a.x * b.y - b.x * a.y;
        y0 = std::min(y0, a.y), y1 = std::max(y1, a.y);
    }
    const float side = area > 0 ? 1.0f : -1.0f;
    const auto at = [&](float y) {
        const float t = y1 > y0 ? std::clamp((y - y0) / (y1 - y0), 0.0f, 1.0f) : 0.0f;
        const auto mix = [&](std::uint8_t a, std::uint8_t b) { return std::uint8_t(std::lround(float(a) + (float(b) - float(a)) * t)); };
        return Color{mix(top.r, bottom.r), mix(top.g, bottom.g), mix(top.b, bottom.b), mix(top.a, bottom.a)};
    };
    // Each corner moved half a pixel in and half a pixel out; between the two the colour fades out.
    std::vector<Point> in(n), out(n);
    for (std::size_t i = 0; i < n; i++) {
        const auto normal = [&](const Point& a, const Point& b) {
            const float dx = b.x - a.x, dy = b.y - a.y, l = std::max(1e-4f, std::hypot(dx, dy));
            return Point{dy / l * side, -dx / l * side};
        };
        const Point n0 = normal(p[(i + n - 1) % n], p[i]), n1 = normal(p[i], p[(i + 1) % n]);
        const float k = 0.5f / std::max(0.25f, 1.0f + n0.x * n1.x + n0.y * n1.y);
        const Point m{(n0.x + n1.x) * k, (n0.y + n1.y) * k};
        in[i] = {p[i].x - m.x, p[i].y - m.y};
        out[i] = {p[i].x + m.x, p[i].y + m.y};
    }
    for (std::size_t i = 2; i < n; i++)
        triangle(plain(in[0], at(in[0].y)), plain(in[i - 1], at(in[i - 1].y)), plain(in[i], at(in[i].y)));
    for (std::size_t i = 0; i < n; i++) {
        const std::size_t j = (i + 1) % n;
        const Color a = at(in[i].y), b = at(in[j].y);
        triangle(plain(in[i], a), plain(out[i], a.faded(0)), plain(out[j], b.faded(0)));
        triangle(plain(in[i], a), plain(out[j], b.faded(0)), plain(in[j], b));
    }
}

void Painter::line(Point a, Point b, float width, Color color) {
    const float dx = b.x - a.x, dy = b.y - a.y, l = std::hypot(dx, dy);
    if (l <= 0) return;
    const float half = std::max(1.0f, width) * 0.5f, ux = dx / l * half, uy = dy / l * half;
    polygon({{a.x - uy, a.y + ux}, {b.x - uy, b.y + ux}, {b.x + uy, b.y - ux}, {a.x + uy, a.y - ux}}, color);
}

void Painter::outline(const std::vector<Point>& p, float width, Color color) {
    // One closed band with mitred corners, so that translucent lines do not show where they meet.
    const std::size_t n = p.size();
    if (n < 3) return;
    float area = 0;
    for (std::size_t i = 0; i < n; i++) area += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
    const float side = area > 0 ? 1.0f : -1.0f, half = std::max(1.0f, width) * 0.5f;
    std::array<std::vector<Point>, 4> ring;  // from outside to inside: clear, full, full, clear
    const float away[4] = {half + 0.5f, half - 0.5f, 0.5f - half, -half - 0.5f};
    for (std::size_t i = 0; i < n; i++) {
        const auto normal = [&](const Point& a, const Point& b) {
            const float dx = b.x - a.x, dy = b.y - a.y, l = std::max(1e-4f, std::hypot(dx, dy));
            return Point{dy / l * side, -dx / l * side};
        };
        const Point n0 = normal(p[(i + n - 1) % n], p[i]), n1 = normal(p[i], p[(i + 1) % n]);
        const float k = 1.0f / std::max(0.25f, 1.0f + n0.x * n1.x + n0.y * n1.y);
        for (std::size_t r = 0; r < 4; r++) ring[r].push_back({p[i].x + (n0.x + n1.x) * k * away[r], p[i].y + (n0.y + n1.y) * k * away[r]});
    }
    for (std::size_t r = 0; r < 3; r++) {
        const Color outer = r == 0 ? color.faded(0) : color, inner = r == 2 ? color.faded(0) : color;
        for (std::size_t i = 0; i < n; i++) {
            const std::size_t j = (i + 1) % n;
            triangle(plain(ring[r][i], outer), plain(ring[r][j], outer), plain(ring[r + 1][j], inner));
            triangle(plain(ring[r][i], outer), plain(ring[r + 1][j], inner), plain(ring[r + 1][i], inner));
        }
    }
}

void Painter::clip(float x, float y, float w, float h) {
    std::array<int, 4> box{0, 0, width_, height_};
    if (w > 0) {
        const int x0 = std::clamp(int(std::round(x)), 0, width_), y0 = std::clamp(int(std::round(y)), 0, height_);
        const int x1 = std::clamp(int(std::round(x + w)), x0, width_), y1 = std::clamp(int(std::round(y + h)), y0, height_);
        box = {x0, height_ - y1, x1 - x0, y1 - y0};  // (OpenGL counts from the bottom)
    }
    batches_.push_back({vertices_.size(), box});
}

// ---------------------------------------------------------------- OpenGL
void Painter::begin(int width, int height) {
    width_ = width, height_ = height;
    vertices_.clear();
    batches_.clear();
    clip(0, 0, 0, 0);
    gl.load();
    if (atlas_.empty()) new_atlas();
}

void Painter::end() {
    flush();
    batches_.clear();
}

void Painter::flush() {
    if (!vertices_.empty() && gl.BindFramebuffer && width_ > 0 && height_ > 0) {
        const bool shader = (render::enabled() || hle::core_profile()) && prepare_shader();
        if (shader) draw_with_shader();
        else if (!hle::core_profile()) draw_fixed_function();
    }
    vertices_.clear();
    if (!batches_.empty()) batches_ = {{0, batches_.back().clip}};
}

bool Painter::prepare_shader() {
    if (program_ || shader_failed_) return program_ != 0;
    shader_failed_ = true;  // until it works
    if (!gl.shaders()) return false;
    const unsigned program = gl.CreateProgram();
    for (const auto& [type, source] : {std::pair{GLenum(GL_VERTEX_SHADER), kVertexShader}, {GLenum(GL_FRAGMENT_SHADER), kFragmentShader}}) {
        const std::string text = render::core_profile::prepare_shader_source(source, hle::core_profile());
        const char* p = text.c_str();
        const unsigned shader = gl.CreateShader(type);
        gl.ShaderSource(shader, 1, &p, nullptr);
        gl.CompileShader(shader);
        GLint ok = 0;
        gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char message[512] = "";
            gl.GetShaderInfoLog(shader, sizeof message, nullptr, message);
            LOGW("menus: shader: %s", message);
            return false;
        }
        gl.AttachShader(program, shader);
        gl.DeleteShader(shader);
    }
    gl.BindAttribLocation(program, 0, "a_position");
    gl.BindAttribLocation(program, 1, "a_texture");
    gl.BindAttribLocation(program, 2, "a_color");
    gl.LinkProgram(program);
    GLint ok = 0;
    gl.GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        LOGW("menus: the shader does not link");
        return false;
    }
    u_scale_ = gl.GetUniformLocation(program, "u_scale");
    u_atlas_ = gl.GetUniformLocation(program, "u_atlas");
    gl.GenVertexArrays(1, &vao_);
    gl.GenBuffers(1, &buffer_);
    program_ = program;
    shader_failed_ = false;
    return true;
}

// Leaves the atlas bound to the active texture unit.
void Painter::upload() {
    const bool first = !texture_;
    if (first) glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    if (first) changed_ = {0, 0, kAtlasSide, kAtlasSide};
    const auto [left, top, right, bottom] = std::exchange(changed_, {});
    const int w = right - left, h = bottom - top;
    if (w <= 0) return;
    std::vector<std::uint8_t> rgba(std::size_t(w) * std::size_t(h) * 4, 255);  // (a format that every OpenGL here has)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            rgba[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4 + 3] = atlas_[std::size_t(top + y) * kAtlasSide + std::size_t(left + x)];
    constexpr GLenum kStore[] = {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS};
    GLint old[4];
    for (int i = 0; i < 4; i++) old[i] = get_int(kStore[i]), glPixelStorei(kStore[i], i == 0 ? 4 : 0);
    constexpr GLenum kUnpackBuffer = 0x88EC, kUnpackBinding = 0x88EF;  // GL_PIXEL_UNPACK_BUFFER
    const GLint unpack = gl.BindBuffer ? get_int(kUnpackBinding) : 0;
    if (unpack) gl.BindBuffer(kUnpackBuffer, 0);
    if (first) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    if (first) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    else glTexSubImage2D(GL_TEXTURE_2D, 0, left, top, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    if (unpack) gl.BindBuffer(kUnpackBuffer, GLuint(unpack));
    for (int i = 0; i < 4; i++) glPixelStorei(kStore[i], old[i]);
}

void Painter::draw_with_shader() {
    // ---- what is changed below, to put back at the end
    const GLint program = get_int(GL_CURRENT_PROGRAM), vao = get_int(GL_VERTEX_ARRAY_BINDING), buffer = get_int(GL_ARRAY_BUFFER_BINDING);
    const GLint unit = get_int(GL_ACTIVE_TEXTURE), frame = get_int(GL_DRAW_FRAMEBUFFER_BINDING);
    const GLint src_rgb = get_int(GL_BLEND_SRC_RGB), dst_rgb = get_int(GL_BLEND_DST_RGB), src_a = get_int(GL_BLEND_SRC_ALPHA),
                dst_a = get_int(GL_BLEND_DST_ALPHA), eq_rgb = get_int(GL_BLEND_EQUATION_RGB), eq_a = get_int(GL_BLEND_EQUATION_ALPHA);
    GLint viewport[4], scissor[4];
    GLboolean mask[4], depth_mask = GL_TRUE;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_SCISSOR_BOX, scissor);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    constexpr GLenum kOff[] = {GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_POLYGON_OFFSET_FILL};
    std::array<bool, std::size(kOff)> was_on{};
    for (std::size_t i = 0; i < std::size(kOff); i++) was_on[i] = glIsEnabled(kOff[i]), glDisable(kOff[i]);
    const bool blend = glIsEnabled(GL_BLEND), scissoring = glIsEnabled(GL_SCISSOR_TEST);

    gl.ActiveTexture(GL_TEXTURE0);
    const GLint texture = get_int(GL_TEXTURE_BINDING_2D);
    // The game's textures are drawn with sampler objects, which would take the place of the atlas's own filtering.
    const GLint sampler = gl.BindSampler ? get_int(GL_SAMPLER_BINDING) : 0;
    if (sampler) gl.BindSampler(0, 0);

    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, hle::g_default_fbo);
    // The frame can have more than the picture attached (normals, for the effects); only the picture is drawn to.
    std::array<GLenum, 4> targets{};
    for (std::size_t i = 0; i < targets.size(); i++) targets[i] = GLenum(get_int(GLenum(GL_DRAW_BUFFER0 + i)));
    const GLenum picture = GL_COLOR_ATTACHMENT0;
    const bool attachments = gl.DrawBuffers && hle::g_default_fbo;  // (the window itself has none)
    if (attachments) gl.DrawBuffers(1, &picture);

    upload();
    glViewport(0, 0, width_, height_);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    gl.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    gl.UseProgram(program_);
    gl.Uniform2f(u_scale_, 2.0f / float(width_), 2.0f / float(height_));
    gl.Uniform1i(u_atlas_, 0);
    gl.BindVertexArray(vao_);
    gl.BindBuffer(GL_ARRAY_BUFFER, buffer_);
    gl.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices_.size() * sizeof(Vertex)), vertices_.data(), GL_STREAM_DRAW);
    for (GLuint i = 0; i < 3; i++) gl.EnableVertexAttribArray(i);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, x)));
    gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, u)));
    gl.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, r)));
    for (std::size_t i = 0; i < batches_.size(); i++) {
        const std::size_t end = i + 1 < batches_.size() ? batches_[i + 1].first : vertices_.size();
        if (end <= batches_[i].first) continue;
        const auto& c = batches_[i].clip;
        glScissor(c[0], c[1], c[2], c[3]);
        glDrawArrays(GL_TRIANGLES, GLint(batches_[i].first), GLsizei(end - batches_[i].first));
    }

    if (attachments) {
        GLsizei count = GLsizei(targets.size());
        while (count > 1 && targets[std::size_t(count - 1)] == GL_NONE) count--;
        gl.DrawBuffers(count, targets.data());
    }
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(frame));
    glBindTexture(GL_TEXTURE_2D, GLuint(texture));
    if (sampler) gl.BindSampler(0, GLuint(sampler));
    gl.ActiveTexture(GLenum(unit));
    gl.BindVertexArray(GLuint(vao));
    gl.BindBuffer(GL_ARRAY_BUFFER, GLuint(buffer));
    gl.UseProgram(GLuint(program));
    gl.BlendFuncSeparate(GLenum(src_rgb), GLenum(dst_rgb), GLenum(src_a), GLenum(dst_a));
    gl.BlendEquationSeparate(GLenum(eq_rgb), GLenum(eq_a));
    enable(GL_BLEND, blend);
    enable(GL_SCISSOR_TEST, scissoring);
    for (std::size_t i = 0; i < std::size(kOff); i++) enable(kOff[i], was_on[i]);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    glDepthMask(depth_mask);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
}

void Painter::draw_fixed_function() {
    const GLint frame = get_int(GL_DRAW_FRAMEBUFFER_BINDING), program = gl.UseProgram ? get_int(GL_CURRENT_PROGRAM) : 0;
    const GLint vao = gl.BindVertexArray ? get_int(GL_VERTEX_ARRAY_BINDING) : 0;
    if (vao) gl.BindVertexArray(0);
    if (program) gl.UseProgram(0);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);  // (with the array buffer)
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, hle::g_default_fbo);
    if (gl.BindBuffer) gl.BindBuffer(GL_ARRAY_BUFFER, 0);

    // Only the first texture unit, and nothing between the texture and the screen.
    const GLint units = gl.ActiveTexture ? std::min(get_int(GL_MAX_TEXTURE_UNITS), 8) : 1;
    for (GLint i = units - 1; i >= 0; i--) {
        if (gl.ActiveTexture) gl.ActiveTexture(GLenum(GL_TEXTURE0 + i));
        glDisable(GL_TEXTURE_2D);
    }
    const GLint sampler = gl.BindSampler ? get_int(GL_SAMPLER_BINDING) : 0;
    if (sampler) gl.BindSampler(0, 0);
    for (GLenum what : {GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_LIGHTING, GL_FOG, GL_ALPHA_TEST, GL_COLOR_LOGIC_OP,
                        GL_POLYGON_OFFSET_FILL, GL_COLOR_MATERIAL, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, GL_CLIP_PLANE0, GL_CLIP_PLANE1})
        glDisable(what);
    upload();
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    glShadeModel(GL_SMOOTH);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glViewport(0, 0, width_, height_);
    for (GLenum mode : {GL_TEXTURE, GL_PROJECTION, GL_MODELVIEW}) {
        glMatrixMode(mode);
        glPushMatrix();
        glLoadIdentity();
        if (mode == GL_PROJECTION) glOrtho(0, width_, height_, 0, -1, 1);
    }
    for (GLenum array : {GL_NORMAL_ARRAY, GL_INDEX_ARRAY, GL_EDGE_FLAG_ARRAY}) glDisableClientState(array);
    using ClientUnit = void(APIENTRY*)(GLenum);
    static const auto client_unit = reinterpret_cast<ClientUnit>(SDL_GL_GetProcAddress("glClientActiveTexture"));
    for (GLint i = units - 1; i >= 0 && client_unit; i--) {
        client_unit(GLenum(GL_TEXTURE0 + i));
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, sizeof(Vertex), &vertices_[0].x);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), &vertices_[0].u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), &vertices_[0].r);
    for (std::size_t i = 0; i < batches_.size(); i++) {
        const std::size_t end = i + 1 < batches_.size() ? batches_[i + 1].first : vertices_.size();
        if (end <= batches_[i].first) continue;
        const auto& c = batches_[i].clip;
        glScissor(c[0], c[1], c[2], c[3]);
        glDrawArrays(GL_TRIANGLES, GLint(batches_[i].first), GLsizei(end - batches_[i].first));
    }

    for (GLenum mode : {GL_MODELVIEW, GL_PROJECTION, GL_TEXTURE}) {
        glMatrixMode(mode);
        glPopMatrix();
    }
    if (sampler) gl.BindSampler(0, GLuint(sampler));
    glPopClientAttrib();
    glPopAttrib();
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(frame));
    if (program) gl.UseProgram(GLuint(program));
    if (vao) gl.BindVertexArray(GLuint(vao));
}

}  // namespace ui
