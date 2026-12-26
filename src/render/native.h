// Native renderer: the game's GL ES 1.1 draw calls, captured as state + vertex data and drawn
// with a modern OpenGL shader path. Lives beside the legacy fixed-function translation; the
// active path is chosen with set_enabled() (port_settings "renderer").
//
// What the game actually uses (measured with --gltrace on gameplay and menu frames): indexed
// triangles only, no buffer objects, vertex data straight from guest memory (short/float
// positions, short/float texcoords, ubyte colours), one texture unit with MODULATE, no GL
// lighting, no skinning extension, linear fog, alpha test, scissor, blend, depth, cull.
#pragma once
#include "vertex_array.h"
#include <string>
#include <vector>
#include <SDL_opengl.h>

#include "memory.h"

namespace render {

// Call with the GL context current (after hle::gles_init_host). Returns false if shaders are
// unavailable (then the legacy path stays active on Compatibility Profile contexts).
bool init(bool core_profile = false);
bool available();
void set_enabled(bool on);
bool enabled();
void set_vertex_prep_optimized(bool on);  // startup A/B switch; Native CPU preparation only

// ---- state mirror, fed by the GLES translation layer for every call it receives (always,
// so the renderer can be switched on at any time)
void matrix_mode(GLenum mode);
void load_identity();
void load_matrix(const float* m);
void mult_matrix(const float* m);
void push_matrix();
void pop_matrix();
void translate(float x, float y, float z);
void scale(float x, float y, float z);
void rotate(float deg, float x, float y, float z);
void frustum(float l, float r, float b, float t, float n, float f);
void ortho(float l, float r, float b, float t, float n, float f);
void enable(GLenum cap, bool on);
void color(float r, float g, float b, float a);
void light_model_ambient(const float* rgba);
void material(GLenum pname, const float* rgba);
void get_matrix(GLenum pname, float out[16]);
void get_color(float out[4]);
void active_texture(int unit);
void bind_texture(int unit, GLuint tex);
// Base format of an uploaded texture (GL_RGB, GL_RGBA, GL_ALPHA, GL_LUMINANCE, GL_LUMINANCE_ALPHA):
// ES 1.1 MODULATE behaves differently per format.
void texture_format(GLuint tex, GLenum base_format);
void set_debug_hud(bool on);
// Texture bookkeeping for the enhanced filtering (sampler objects used by the native path only):
void tex_param(GLuint tex, GLenum pname, GLenum value);  // MIN/MAG filter, WRAP_S/T as the game set them
void texture_level(GLuint tex, int level);                // a level was uploaded (0 = base image changed)
void texture_game_mipmaps(GLuint tex);                    // the game generated the mip chain itself
void texture_is_target(GLuint tex);                       // attached to a framebuffer (rendered into)
void texture_specular_map(GLuint tex, const unsigned char* luma, int w, int h);  // optional authored specular mask (1-byte luma)
void texture_clear_specular(GLuint tex);
void texture_deleted(GLuint tex);

// Anisotropic filtering level for 3D draws on the native path (1 = off: the game's own filtering).
// Above 1, textures the game left without mipmaps also get a generated mip chain.
void set_anisotropy(int level);
int anisotropy();
int max_anisotropy();
// Reversed-Z (far = 0) into the float depth buffer on the native path: far more depth precision at
// distance. reversed_z() is true while native draws use it (the frame's depth clear must match).
void set_reversed_z(bool on);
bool reversed_z();
// Post-processing of the 3D scene on the native path (the HUD is drawn after it, unaffected).
// Levels: 0 off, 1 low, 2 medium, 3 high.
void set_bloom(int level);
void set_sharpen(int level);
void set_ao(int level);  // ambient occlusion 0-3
void set_ao_debug(bool on);
void set_normals_debug(bool on);
void set_lights(int level);  // dynamic lights 0-3
int lights_level();
void set_specular(int level);  // specular highlights from the dynamic lights, 0-3
int specular();
void set_shadows(int level);  // shadows of moving objects, 0-3
int shadows();
void set_shadow_debug(bool on);
void set_vignette(bool on);  // darkened picture edges (3D scene only)
// dev: one line on what the last frame was drawn with (lights, shadow tiles, fog, tint)
std::string report();
// dev: recompiles the post-processing shaders from the raw strings of a native.cpp on disk (no rebuild);
// done at the next frame's post pass, result through `done`
void reload_shaders(const std::string& source_path, void (*done)(const std::string&));
void texture_pixels(unsigned tex, const unsigned char* rgba, int w, int h);  // the game uploaded this level-0 image
void set_perf_log(bool on);  // dev: log slow frames with where the renderer's CPU time went
int set_fog_veil(int on);  // dev: 0/1 lighting kept off fog (-1: no change); returns last frame's fog draws
bool vignette();
void set_light_shadows(bool on);
// Dev: how the level's painted vertex lighting is drawn: 0 normal, 1 hidden, 2 alone (no textures).
void set_vertex_color_debug(int mode);
int vertex_color_debug();
void set_glow_gain(float v);  // dev: brightness of panel glow lights
void set_env_shadows(bool on);
// A glowing effect at the player seen in the last frame (the plasma saw's blade): where, and its colour.
bool player_glow(float pos[3], float color[3]);
void set_env_light(int level);  // 0-3: how far the game's painted lighting is turned down (0 = not at all)
int env_light();
void probe(float x, float y, float z, float r);  // dev: log meshes and lights near a point (r 0 = stop)  // dev: level geometry casts shadows from the fixtures
void set_lshade(float v);  // dev: darkness of the shadows the level's fixtures cast, 0-1
void set_fanshade(float v);  // dev: darkness of fan blade shadows on characters, 0-1
void set_tile_debug(int tile);  // dev: show light N's shadow map result (1-8), 0 = off  // dynamic lights cast shadows
bool light_shadows();
void scene_changed();  // a level is loading: forget which meshes move
struct Light {
    float pos[3];  // eye space
    float radius;
    float color[3];
    float dir[3] = {0, 0, 0};  // spotlights: unit direction (eye space)
    float cos_outer = 0;       // spotlights: cosine of the cone's half angle (0 = point light)
    float wpos[3] = {0, 0, 0}, wdir[3] = {0, -1, 0};  // world space (lights that get a shadow map)
    int tile = -1;             // its live tile in the shadow atlas (things that move), or -1
    int bake = -1;             // its kept map of the still scene, or -1
    int glow = 0;              // 1: light of a glowing panel (door hologram, screen) found while drawing
    unsigned long long id = 0; // stable identity of a light that stays in the world (keeps its shadow map)
    bool rotating = false;     // its direction changes every frame (alarm beacons)
    float gobo = 0, phase = 0; // gobo 1: a ceiling fan's light, shadowed by three blades at heading `phase`
    // gobo 2: shadowed by the game's own floor shadow texture: gm maps a world x,z offset from the fan's axis
    // at floor level to a texture offset from guv; gh = height of the light above that floor
    float gm[4] = {0, 0, 0, 0}, guv[2] = {0.5f, 0.5f}, gh = 1;
};
// Dev: the lights fixed at the start of the last frame (alarm spotlights, lit strip lights), world space.
std::vector<Light> debug_frame_lights();  // dev: thread-safe snapshot of last frame's fixed lights
void set_ao_tuning(float gain, float radius);  // dev: occlusion gain, radius override (0 = default)
int ao();
int bloom();
int sharpen();  // debug: draw depth-test-off (HUD) draws flat magenta
void tex_env_mode(int unit, GLenum mode);
void tex_env_color(int unit, const float* rgba);
void blend_func(GLenum src, GLenum dst);
void depth_func(GLenum f);
void depth_mask(bool on);
void color_mask(bool r, bool g, bool b, bool a);
void alpha_func(GLenum f, float ref);
void cull_face(GLenum mode);
void front_face(GLenum mode);
void fog_mode(GLenum mode);
void fog_param(GLenum pname, float v);
void fog_color(const float* rgba);
void scissor(int x, int y, int w, int h);
void viewport(int x, int y, int w, int h);
void polygon_offset(float factor, float units);

enum { A_VERTEX, A_NORMAL, A_COLOR, A_TEX0, A_TEX1, A_COUNT };
void set_array(int which, const Array& a);

// ---- drawing (replaces the legacy glDrawElements / glDrawArrays when enabled)
void draw_elements(GLenum mode, int count, GLenum index_type, const void* indices);
void draw_arrays(GLenum mode, int first, int count);

// Per-frame hooks
void begin_frame();
void end_frame();
void frame_sync();          // caps CPU->GPU frames-in-flight via glFenceSync after swap
void reset_draw_buffers();  // restores default FBO draw buffers to COLOR_ATTACHMENT0 before clears/legacy ops
void trace_next_frame();    // debug: log every native draw of the next frame

// Parts of the picture left out or cut down, to measure what each one costs (perf_probe.cpp). Never saved.
struct Experiment {
    bool no_draws = false;           // nothing is drawn: what is left is the main thread's work
    bool shadows_each = false;       // drawn into the shadow maps right after each mesh, as before v1.4.2, not after the scene
    int light_loop = 0;              // the final pass's way through the lights: 0 a bit each, 1 all (before v1.4.2), 2 lists
    bool no_shadow_draws = false;    // the shadow map is looked up but not drawn
    bool no_shadow_look_up = false;  // drawn but not looked up
    bool write_normals = false;      // the scene also writes the lighting's layers, with no effect using them
    bool quarter_final = false;      // the final pass covers a quarter of the picture
    int max_lights = 128;
};
void set_experiment(const Experiment& e);

struct OverlayRect {
    float x, y, w, h;
    unsigned rgba;
};
struct OverlayLine {
    float x0, y0, x1, y1;
    unsigned rgba;
};
// Draws host UI overlays (FPS counter, console, prompts) using the native shader + streaming ring
// instead of glPushAttrib(GL_ALL_ATTRIB_BITS) / immediate-mode glBegin. Returns false if unavailable.
bool draw_overlay(const OverlayRect* rects, size_t nrects, const OverlayLine* lines, size_t nlines, int rw, int rh);
// Core-profile letterboxed presentation blit of `tex` into the default window framebuffer (FBO 0).
// Leaves FBO 0 bound across SDL_GL_SwapWindow(). Returns false if the presentation program is unavailable.
bool present_texture(GLuint tex, int win_w, int win_h, int x, int y, int w, int h);
// Core-profile OES_draw_texture helper rendered via the main shader + streaming ring.
void draw_tex(float x, float y, float z, float w, float h, float u0, float v0, float u1, float v1, const int vp[4]);

}  // namespace render
