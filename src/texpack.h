// Texture packs.
//
// Every texture the game uploads is identified by a hash of its decoded pixels (its GL name changes from
// run to run; its content does not). <game folder>/mods/textures/<any pack>/ may hold, for a hash H:
//   H.png      replacement colour texture (any size)
#pragma once
#include <string>
#include <vector>

#include "memory.h"

namespace texpack {

struct Image {
    int w = 0, h = 0;
    std::vector<u8> px;  // RGBA
};

// Scans <base>/mods/textures/*/ (packs in name order, later ones win), optional HD KTX directory
// (e.g. <gamedata>/texture_hd/), and optional staged iPad 2 assets (<gamedata>/ios_assets/ matched
// against <assets>/published/textures/). `dump`: also write every texture the game uploads to
// <base>/mods/textures/_dump/<hash>.png, for pack makers.
void init(const std::string& base, bool packs_enabled, bool dump, const std::string& extra_hd_dir = {},
          const std::string& android_assets_dir = {}, const std::string& ios_assets_dir = {});
bool packs_enabled();
int pack_files();           // total files found (PNG + HD KTX + iPad 2 diffuse/specular; 0 = none)
int hd_ktx_files();         // HD KTX1 textures found (0 = none)
int ipad_diffuse_files();   // iPad 2 HD diffuse overrides matched (0 = none)
int ipad_specular_files();  // iPad 2 specular maps matched (0 = none)
bool need_raw_upload_hash();

u32 hash(const u8* rgba, int w, int h);

// Called with each level-0 image the game uploads (RGBA). Notes its hash for the GL texture, dumps it if
// asked, and returns the pack's replacement colour image, or null.
const Image* on_upload(unsigned tex, const u8* rgba, int w, int h);
void on_delete(unsigned tex);
u32 hash_of(unsigned tex);  // 0 = unknown

// Optional 64-bit raw upload hash HD KTX1 & iPad 2 M3G texture overrides (decoded on demand; not cached in RAM).
bool need_decoded_stock();  // true if PNG packs or texture dumping require decoded stock RGBA
bool has_hd_ktx(u64 raw_hash64);
bool has_user_mod_ktx(u64 raw_hash64);
bool load_hd_ktx(u64 raw_hash64, int max_gl_dim, std::vector<Image>& mips_out);
bool has_ipad_diffuse(u64 raw_hash64);
bool load_ipad_diffuse(u64 raw_hash64, int max_gl_dim, Image& out);
bool has_ipad_specular(u64 raw_hash64);
bool load_ipad_specular(u64 raw_hash64, int max_gl_dim, int& w_out, int& h_out, std::vector<u8>& luma_out);

// Whether a page of the game's own interface atlases (RGBA, bottom row first, as uploaded) should be kept, because there is
// something better for it than the iPad's double-size one: a mod's picture, or an HD texture larger than that.
bool interface_page_has_better(const u8* rgba, int w, int h);

bool load_png(const std::string& path, Image& out);
bool save_png(const std::string& path, const u8* rgba, int w, int h);

}  // namespace texpack
