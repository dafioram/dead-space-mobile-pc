#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "fsb4.h"
#include "host_file.h"
#include "ipad_textures.h"
#include "m3g_image.h"
#include "tex_decode.h"

namespace {

void wr32(std::vector<std::uint8_t>& buf, std::uint32_t v) {
    buf.push_back(std::uint8_t(v & 0xFFu));
    buf.push_back(std::uint8_t((v >> 8) & 0xFFu));
    buf.push_back(std::uint8_t((v >> 16) & 0xFFu));
    buf.push_back(std::uint8_t((v >> 24) & 0xFFu));
}

void wr16(std::vector<std::uint8_t>& buf, std::uint16_t v) {
    buf.push_back(std::uint8_t(v & 0xFFu));
    buf.push_back(std::uint8_t((v >> 8) & 0xFFu));
}

std::uint32_t pack_opaque_a(int r5, int g5, int b4) {
    return 0x8000u | (std::uint32_t(r5 & 31) << 10) | (std::uint32_t(g5 & 31) << 5) | (std::uint32_t(b4 & 15) << 1);
}

std::uint32_t pack_opaque_b(int r5, int g5, int b5) {
    return (0x8000u | (std::uint32_t(r5 & 31) << 10) | (std::uint32_t(g5 & 31) << 5) | std::uint32_t(b5 & 31)) << 16;
}

std::uint32_t pack_trans_a(int a3, int r4, int g4, int b3) {
    return (std::uint32_t(a3 & 7) << 12) | (std::uint32_t(r4 & 15) << 8) | (std::uint32_t(g4 & 15) << 4) |
           (std::uint32_t(b3 & 7) << 1);
}

std::uint32_t pack_trans_b(int a3, int r4, int g4, int b4) {
    return ((std::uint32_t(a3 & 7) << 12) | (std::uint32_t(r4 & 15) << 8) | (std::uint32_t(g4 & 15) << 4) |
            std::uint32_t(b4 & 15)) << 16;
}

std::vector<std::uint8_t> build_m3g_image(std::uint8_t fmt, std::uint32_t w, std::uint32_t h,
                                          const std::vector<std::uint8_t>& pixels, bool with_user_param = false) {
    std::vector<std::uint8_t> obj;
    wr32(obj, 0);  // userID
    wr32(obj, 0);  // animTrackCount
    wr32(obj, with_user_param ? 1u : 0u);
    if (with_user_param) {
        wr32(obj, 42u);
        wr32(obj, 4u);
        obj.insert(obj.end(), {'t', 'e', 's', 't'});
    }
    obj.push_back(fmt);
    obj.push_back(0);  // immutable
    wr32(obj, w);
    wr32(obj, h);
    wr32(obj, 0);  // palette size
    wr32(obj, std::uint32_t(pixels.size()));
    obj.insert(obj.end(), pixels.begin(), pixels.end());

    std::vector<std::uint8_t> sec;
    sec.push_back(10);  // Image2D
    wr32(sec, std::uint32_t(obj.size()));
    sec.insert(sec.end(), obj.begin(), obj.end());

    static const std::uint8_t kMagic[12] = {0xAB, 'I', 'M', '-', 'M', '3', 'G', 0xBB, '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> file(kMagic, kMagic + 12);
    file.push_back(0);  // uncompressed
    wr32(file, std::uint32_t(9 + sec.size() + 4));
    wr32(file, std::uint32_t(sec.size()));
    file.insert(file.end(), sec.begin(), sec.end());
    wr32(file, 0);  // dummy checksum
    return file;
}

void test_pvrtc4_basic_and_punchthrough() {
    // 8x8 = 2x2 blocks (32 bytes): solid red in A, solid blue in B.
    std::vector<std::uint8_t> raw;
    const std::uint32_t col_std = pack_opaque_a(31, 0, 0) | pack_opaque_b(0, 0, 31);
    const std::uint32_t mod_a = 0x00000000u;  // all 0 -> color A (red)
    for (int i = 0; i < 4; i++) {
        wr32(raw, mod_a);
        wr32(raw, col_std);
    }
    assert(tex_decode::pvrtc4_data_size(8, 8) == 32);
    assert(tex_decode::pvrtc4_data_size(4, 4) == 32);  // minimum 8x8 block grid
    auto img = tex_decode::decode_pvrtc4(raw.data(), 8, 8, false);
    assert(img.size() == 8 * 8 * 4);
    for (std::size_t i = 0; i < 64; i++) {
        assert(img[i * 4 + 0] == 255);
        assert(img[i * 4 + 1] == 0);
        assert(img[i * 4 + 2] == 0);
        assert(img[i * 4 + 3] == 255);
    }

    // All 3 -> color B (blue)
    raw.clear();
    for (int i = 0; i < 4; i++) {
        wr32(raw, 0xFFFFFFFFu);
        wr32(raw, col_std);
    }
    img = tex_decode::decode_pvrtc4(raw.data(), 8, 8, true);
    for (std::size_t i = 0; i < 64; i++) {
        assert(img[i * 4 + 0] == 0);
        assert(img[i * 4 + 1] == 0);
        assert(img[i * 4 + 2] == 255);
        assert(img[i * 4 + 3] == 255);
    }

    // Punch-through mode (bit 0 = 1) with modulation index 2 -> forced alpha=0 when has_alpha=true,
    // and alpha=255 when has_alpha=false.
    raw.clear();
    const std::uint32_t col_punch = col_std | 1u;
    const std::uint32_t mod_punch = 0xAAAAAAAAu;  // every 2-bit entry == 2
    for (int i = 0; i < 4; i++) {
        wr32(raw, mod_punch);
        wr32(raw, col_punch);
    }
    auto img_rgba = tex_decode::decode_pvrtc4(raw.data(), 8, 8, true);
    auto img_rgb = tex_decode::decode_pvrtc4(raw.data(), 8, 8, false);
    for (std::size_t i = 0; i < 64; i++) {
        assert(img_rgba[i * 4 + 0] >= 127 && img_rgba[i * 4 + 0] <= 128);
        assert(img_rgba[i * 4 + 2] >= 127 && img_rgba[i * 4 + 2] <= 128);
        assert(img_rgba[i * 4 + 3] == 0);
        assert(img_rgb[i * 4 + 3] == 255);
    }

    // Transparent endpoints (A3=4 -> A4=8 -> 136)
    raw.clear();
    const std::uint32_t col_trans = pack_trans_a(4, 15, 0, 0) | pack_trans_b(4, 15, 0, 0);
    for (int i = 0; i < 4; i++) {
        wr32(raw, 0x00000000u);
        wr32(raw, col_trans);
    }
    img = tex_decode::decode_pvrtc4(raw.data(), 8, 8, true);
    assert(img[0] == 255 && img[1] == 0 && img[2] == 0 && img[3] == 136);

    // Non-square twiddle verification (16x8 -> bw=4, bh=2)
    assert(tex_decode::pvrtc_twiddle(0, 0, 4, 2) == 0);
    assert(tex_decode::pvrtc_twiddle(0, 1, 4, 2) == 1);
    assert(tex_decode::pvrtc_twiddle(1, 0, 4, 2) == 2);
    assert(tex_decode::pvrtc_twiddle(1, 1, 4, 2) == 3);
    assert(tex_decode::pvrtc_twiddle(2, 0, 4, 2) == 4);
    assert(tex_decode::pvrtc_twiddle(3, 1, 4, 2) == 7);
}

void test_m3g_image_parser() {
    // Uncompressed RGB888 with user parameter
    std::vector<std::uint8_t> rgb = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    auto m3g = build_m3g_image(m3g_image::kFormatRgb, 2, 2, rgb, true);
    m3g_image::Image2D info;
    std::string err;
    assert(m3g_image::parse_image2d(m3g.data(), m3g.size(), info, &err));
    assert(info.format == m3g_image::kFormatRgb && info.width == 2 && info.height == 2);
    std::vector<std::uint8_t> rgba;
    assert(m3g_image::decode_image2d_rgba(m3g.data(), m3g.size(), info, rgba, &err));
    assert(rgba.size() == 16);
    assert(rgba[0] == 10 && rgba[1] == 20 && rgba[2] == 30 && rgba[3] == 255);
    assert(rgba[12] == 100 && rgba[13] == 110 && rgba[14] == 120 && rgba[15] == 255);

    // PVRTC4 RGBA inside M3G
    std::vector<std::uint8_t> pvrtc;
    const std::uint32_t col = pack_opaque_a(0, 31, 0) | pack_opaque_b(0, 31, 0);
    for (int i = 0; i < 4; i++) {
        wr32(pvrtc, 0u);
        wr32(pvrtc, col);
    }
    auto m3g_pvr = build_m3g_image(m3g_image::kFormatPvrtc4Rgba, 8, 8, pvrtc);
    assert(m3g_image::parse_image2d(m3g_pvr.data(), m3g_pvr.size(), info, &err));
    assert(m3g_image::decode_image2d_rgba(m3g_pvr.data(), m3g_pvr.size(), info, rgba, &err));
    assert(rgba.size() == 8 * 8 * 4);
    assert(rgba[0] == 0 && rgba[1] == 255 && rgba[2] == 0 && rgba[3] == 255);

    // Truncated file rejected cleanly
    assert(!m3g_image::parse_image2d(m3g_pvr.data(), 10, info, &err));
    assert(!m3g_image::parse_image2d(m3g_pvr.data(), m3g_pvr.size() - 5, info, &err));
}

void test_fsb4_reader() {
    // Build a synthetic 2-sample FSB4 bank (mono + stereo, with FMOD 16B/32B loop-overlap padding).
    std::vector<std::uint8_t> shdr;
    auto push_sample_hdr = [&](const char* name, std::uint32_t frames, std::uint32_t bytes, std::uint32_t rate,
                               std::uint16_t ch) {
        std::size_t base = shdr.size();
        shdr.resize(base + 80, 0);
        shdr[base + 0] = 80;
        shdr[base + 1] = 0;
        std::strncpy(reinterpret_cast<char*>(shdr.data() + base + 2), name, 30);
        auto set32 = [&](std::size_t off, std::uint32_t v) {
            shdr[base + off + 0] = std::uint8_t(v & 0xFFu);
            shdr[base + off + 1] = std::uint8_t((v >> 8) & 0xFFu);
            shdr[base + off + 2] = std::uint8_t((v >> 16) & 0xFFu);
            shdr[base + off + 3] = std::uint8_t((v >> 24) & 0xFFu);
        };
        set32(32, frames);
        set32(36, bytes);
        set32(40, 0);
        set32(44, frames > 0 ? frames - 1 : 0);
        set32(48, fsb4::kModePcm16);
        set32(52, rate);
        shdr[base + 62] = std::uint8_t(ch & 0xFFu);
        shdr[base + 63] = std::uint8_t((ch >> 8) & 0xFFu);
    };
    push_sample_hdr("fire_loop", 4, 4 * 2 + 16, 44100, 1);
    push_sample_hdr("active_reload", 3, 3 * 4 + 32, 22050, 2);

    std::vector<std::uint8_t> pcm_data;
    const std::int16_t s0[4] = {100, -200, 32767, -32768};
    for (std::int16_t v : s0) wr16(pcm_data, static_cast<std::uint16_t>(v));
    pcm_data.resize(pcm_data.size() + 16, 0x77);  // FMOD trailing mono padding
    const std::int16_t s1[6] = {1, 2, 3, 4, -5, -6};
    for (std::int16_t v : s1) wr16(pcm_data, static_cast<std::uint16_t>(v));
    pcm_data.resize(pcm_data.size() + 32, 0x55);  // FMOD trailing stereo padding

    std::vector<std::uint8_t> bank;
    bank.insert(bank.end(), {'F', 'S', 'B', '4'});
    wr32(bank, 2u);
    wr32(bank, std::uint32_t(shdr.size()));
    wr32(bank, std::uint32_t(pcm_data.size()));
    wr32(bank, 0x00040000u);
    wr32(bank, 0x00000040u);
    bank.resize(48, 0);
    bank.insert(bank.end(), shdr.begin(), shdr.end());
    bank.insert(bank.end(), pcm_data.begin(), pcm_data.end());

    std::vector<fsb4::Sample> samples;
    std::string err;
    assert(fsb4::parse_bank(bank.data(), bank.size(), samples, &err));
    assert(samples.size() == 2);
    assert(samples[0].name == "fire_loop" && samples[0].channels == 1 && samples[0].sample_rate == 44100);
    assert(samples[1].name == "active_reload" && samples[1].channels == 2 && samples[1].sample_rate == 22050);

    std::vector<std::int16_t> out0, out1;
    assert(fsb4::extract_pcm16(bank.data(), bank.size(), samples[0], out0, &err));
    assert(out0.size() == 4 && out0[0] == 100 && out0[1] == -200 && out0[2] == 32767 && out0[3] == -32768);

    assert(fsb4::extract_pcm16(bank.data(), bank.size(), samples[1], out1, &err));
    assert(out1.size() == 6 && out1[0] == 1 && out1[4] == -5 && out1[5] == -6);

    auto wav = fsb4::make_wav(out0.data(), 4, 44100, 1);
    assert(wav.size() == 44 + 8);
    assert(std::memcmp(wav.data(), "RIFF", 4) == 0 && std::memcmp(wav.data() + 8, "WAVE", 4) == 0);

    // Reject bad magic / truncated buffer
    assert(!fsb4::parse_bank(bank.data(), 16, samples, &err));
    bank[0] = 'X';
    assert(!fsb4::parse_bank(bank.data(), bank.size(), samples, &err));
}

void write_file_bytes(const std::filesystem::path& p, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::FILE* f = host_file::open(host_file::utf8(p), "wb");
    assert(f != nullptr);
    assert(std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size());
    std::fclose(f);
}

std::vector<std::uint8_t> make_pvrtc4_solid(int w, int h, int r5, int g5, int b4) {
    const int blocks = ((w < 8 ? 8 : w) / 4) * ((h < 8 ? 8 : h) / 4);
    const std::uint32_t col = pack_opaque_a(r5, g5, b4) | pack_opaque_b(0, 0, 0);
    std::vector<std::uint8_t> raw;
    raw.reserve(std::size_t(blocks) * 8u);
    for (int i = 0; i < blocks; ++i) {
        wr32(raw, 0x00000000u);  // all color A
        wr32(raw, col);
    }
    return raw;
}

void test_ipad_textures_index_and_decode() {
    namespace fs = std::filesystem;

    // 1. Level-0 info mapping & upload hash consistency.
    std::uint32_t gl_fmt = 0;
    std::size_t bytes = 0;
    assert(ipad_textures::android_m3g_level0_info(99, 8, 4, gl_fmt, bytes) && gl_fmt == 0x1907u && bytes == 96);
    assert(ipad_textures::android_m3g_level0_info(100, 8, 4, gl_fmt, bytes) && gl_fmt == 0x1908u && bytes == 128);
    assert(ipad_textures::android_m3g_level0_info(116, 8, 8, gl_fmt, bytes) && gl_fmt == tex_decode::k_ETC1_RGB8 && bytes == 32);
    assert(ipad_textures::android_m3g_level0_info(120, 8, 8, gl_fmt, bytes) && gl_fmt == tex_decode::k_ATC_RGB && bytes == 32);
    assert(ipad_textures::android_m3g_level0_info(121, 8, 8, gl_fmt, bytes) && gl_fmt == tex_decode::k_ATC_RGBA_EXPLICIT && bytes == 64);
    assert(ipad_textures::android_m3g_level0_info(125, 16, 8, gl_fmt, bytes) && gl_fmt == tex_decode::k_PVRTC_RGBA_4BPPV1 && bytes == 64);
    assert(ipad_textures::android_m3g_level0_info(124, 4, 4, gl_fmt, bytes) && gl_fmt == tex_decode::k_PVRTC_RGB_4BPPV1 && bytes == 32);
    assert(!ipad_textures::android_m3g_level0_info(126, 8, 8, gl_fmt, bytes));

    // Verify level-0 hash ignores trailing mip data in Android M3G pixel buffer.
    std::vector<std::uint8_t> etc_l0(32, 0x3Au);
    std::vector<std::uint8_t> etc_with_mips = etc_l0;
    etc_with_mips.resize(32 + 8 + 8, 0xCCu);
    auto m3g_etc = build_m3g_image(116, 8, 8, etc_with_mips);
    std::uint64_t hash_etc = 0;
    m3g_image::Image2D parsed_etc;
    assert(ipad_textures::compute_m3g_upload_hash(m3g_etc.data(), m3g_etc.size(), hash_etc, parsed_etc));
    assert(hash_etc == ktx::fnv1a_64_upload_hash(8, 8, tex_decode::k_ETC1_RGB8, etc_l0.data(), etc_l0.size()));

    // 2. End-to-end scan on a temporary directory tree.
    const fs::path root = fs::temp_directory_path() / "deadspace-ipad-tex-tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path and_tex = root / "assets" / "published" / "textures";
    const fs::path ip2_tex = root / "ios_assets" / "published_ipad2" / "textures";

    // Case A: Higher-res PVRTC4 diffuse (16x16 over 8x8 ETC1) + matching 16x16 specular map.
    // Use mixed case filenames to verify case-insensitive matching.
    write_file_bytes(and_tex / "Texture_Suit.m3g", m3g_etc);
    write_file_bytes(ip2_tex / "texture_suit.m3g",
                     build_m3g_image(m3g_image::kFormatPvrtc4Rgb, 16, 16, make_pvrtc4_solid(16, 16, 31, 0, 0)));
    // Specular map: solid mid-green RGB (0, 200, 0) -> luma = (150*200 + 128) >> 8 = 117.
    std::vector<std::uint8_t> spec_rgb(16 * 16 * 3, 0);
    for (std::size_t i = 0; i < 16 * 16; ++i) spec_rgb[i * 3 + 1] = 200;
    write_file_bytes(ip2_tex / "TEXTURE_SUIT_spec.m3g",
                     build_m3g_image(m3g_image::kFormatRgb, 16, 16, spec_rgb));

    // Case B: Equal-res PVRTC4 diffuse (8x8 over 8x8 RGBA) must NOT replace diffuse,
    //         but its matching 8x8 *_spec.m3g MUST still attach.
    std::vector<std::uint8_t> rgba_8x8(8 * 8 * 4, 0x55u);
    auto m3g_rgba = build_m3g_image(100, 8, 8, rgba_8x8);
    std::uint64_t hash_rgba = 0;
    m3g_image::Image2D parsed_rgba;
    assert(ipad_textures::compute_m3g_upload_hash(m3g_rgba.data(), m3g_rgba.size(), hash_rgba, parsed_rgba));
    write_file_bytes(and_tex / "texture_equal.m3g", m3g_rgba);
    write_file_bytes(ip2_tex / "texture_equal.m3g",
                     build_m3g_image(m3g_image::kFormatPvrtc4Rgba, 8, 8, make_pvrtc4_solid(8, 8, 0, 31, 0)));
    write_file_bytes(ip2_tex / "texture_equal_spec.m3g",
                     build_m3g_image(m3g_image::kFormatPvrtc4Rgb, 8, 8, make_pvrtc4_solid(8, 8, 31, 31, 15)));

    // Case C: Equal-res uncompressed RGB (99) over Android ETC1 (116) IS a valid upgrade.
    std::vector<std::uint8_t> etc_c(32, 0x7Bu);
    auto m3g_etc_c = build_m3g_image(116, 8, 8, etc_c);
    std::uint64_t hash_c = 0;
    assert(ipad_textures::compute_m3g_upload_hash(m3g_etc_c.data(), m3g_etc_c.size(), hash_c, parsed_etc));
    write_file_bytes(and_tex / "texture_uncomp.m3g", m3g_etc_c);
    write_file_bytes(ip2_tex / "texture_uncomp.m3g",
                     build_m3g_image(m3g_image::kFormatRgb, 8, 8, std::vector<std::uint8_t>(8 * 8 * 3, 255)));

    // Case D: Aspect ratio mismatch (16x8 over 8x8) must be rejected for both diffuse and specular.
    std::vector<std::uint8_t> etc_d(32, 0x91u);
    auto m3g_etc_d = build_m3g_image(116, 8, 8, etc_d);
    std::uint64_t hash_d = 0;
    assert(ipad_textures::compute_m3g_upload_hash(m3g_etc_d.data(), m3g_etc_d.size(), hash_d, parsed_etc));
    write_file_bytes(and_tex / "texture_badar.m3g", m3g_etc_d);
    write_file_bytes(ip2_tex / "texture_badar.m3g",
                     build_m3g_image(m3g_image::kFormatRgb, 16, 8, std::vector<std::uint8_t>(16 * 8 * 3, 255)));
    write_file_bytes(ip2_tex / "texture_badar_spec.m3g",
                     build_m3g_image(m3g_image::kFormatRgb, 16, 8, std::vector<std::uint8_t>(16 * 8 * 3, 255)));

    ipad_textures::Index idx;
    idx.scan(host_file::utf8(root / "assets"), host_file::utf8(root / "ios_assets"));
    assert(idx.diffuse_count() == 2);  // Suit + Uncomp
    assert(idx.specular_count() == 2); // Suit + Equal

    const auto* e_suit = idx.find(hash_etc);
    assert(e_suit && !e_suit->diffuse_path.empty() && e_suit->diffuse_w == 16 && e_suit->diffuse_h == 16);
    assert(!e_suit->spec_path.empty() && e_suit->spec_w == 16 && e_suit->spec_h == 16);

    const auto* e_equal = idx.find(hash_rgba);
    assert(e_equal && e_equal->diffuse_path.empty() && !e_equal->spec_path.empty());

    const auto* e_uncomp = idx.find(hash_c);
    assert(e_uncomp && !e_uncomp->diffuse_path.empty() && e_uncomp->spec_path.empty());

    assert(idx.find(hash_d) == nullptr);

    // 3. Decode diffuse & specular with max_gl_dim box downscale.
    int dw = 0, dh = 0;
    std::vector<std::uint8_t> rgba;
    assert(ipad_textures::decode_diffuse_rgba(e_suit->diffuse_path, 8, dw, dh, rgba));
    assert(dw == 8 && dh == 8 && rgba.size() == 8 * 8 * 4);
    assert(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255);

    int sw = 0, sh = 0;
    std::vector<std::uint8_t> luma;
    assert(ipad_textures::decode_specular_luma(e_suit->spec_path, 8, sw, sh, luma));
    assert(sw == 8 && sh == 8 && luma.size() == 8 * 8);
    assert(luma[0] == 117);

    fs::remove_all(root, ec);
}

// Textures Android does not have: matched by the iPad's own smaller version.
void test_ipad_only_textures() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "deadspace-ipad-only-tex-tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path small = root / "ios_assets" / "published" / "textures", hd = root / "ios_assets" / "published_ipad2" / "textures";
    const auto image = [](int size, int g) {
        return build_m3g_image(m3g_image::kFormatPvrtc4Rgba, size, size, make_pvrtc4_solid(size, size, 0, g, 0));
    };
    const auto hash = [](const std::vector<std::uint8_t>& file) {
        std::uint64_t h = 0;
        m3g_image::Image2D parsed;
        assert(ipad_textures::compute_m3g_upload_hash(file.data(), file.size(), h, parsed));
        return h;
    };
    const auto rifle = image(8, 31), flame = image(8, 20), other = image(8, 10), android = image(8, 5);
    fs::create_directories(root / "assets" / "published" / "textures");
    write_file_bytes(small / "texture_burst_rifle.m3g", rifle);
    write_file_bytes(hd / "texture_burst_rifle.m3g", image(16, 31));
    write_file_bytes(hd / "texture_burst_rifle_spec.m3g", image(16, 31));
    write_file_bytes(small / "texture_burst_rifle_vent_flame.m3g", flame);  // no larger one
    write_file_bytes(hd / "texture_burst_rifle_vent_flame.m3g", flame);
    write_file_bytes(small / "texture_not_listed.m3g", other);
    write_file_bytes(hd / "texture_not_listed.m3g", image(16, 10));

    ipad_textures::Index idx;
    const auto scan = [&] { idx.scan(host_file::utf8(root / "assets"), host_file::utf8(root / "ios_assets")); };
    scan();
    assert(idx.diffuse_count() == 1 && idx.specular_count() == 1);
    const auto* e = idx.find(hash(rifle));
    assert(e && e->diffuse_w == 16 && e->spec_w == 16);
    assert(!idx.find(hash(flame)) && !idx.find(hash(other)));

    // If Android has a texture of that name, the game uploads that one.
    write_file_bytes(root / "assets" / "published" / "textures" / "texture_burst_rifle.m3g", android);
    scan();
    assert(idx.find(hash(android)) && !idx.find(hash(rifle)));
    fs::remove_all(root, ec);
}

}  // namespace

int main() {
    test_ipad_only_textures();
    test_pvrtc4_basic_and_punchthrough();
    test_m3g_image_parser();
    test_fsb4_reader();
    test_ipad_textures_index_and_decode();
    std::puts("ios_asset_decoders_tests: PASS");
    return 0;
}
