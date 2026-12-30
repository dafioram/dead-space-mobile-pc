#include "achievement_popup.h"

#include <bit>

#include "config.h"
#include "cpu.h"
#include "elf_loader.h"
#include "memory.h"
#include "menu_geometry.h"

namespace achievement_popup {
namespace {

constexpr u32 kWidth = 4;  // SpriteGraphicsLayer: the screen's width in pixels, in the middle of which the box is placed
constexpr u32 kFromU = 8, kToU = 0x10, kImageWidth = 0x28, kImageScale = 0x30;  // TextureImage

u32 g_draw = 0, g_push = 0, g_pop = 0, g_translate = 0, g_scale = 0;
bool g_scaled = false;
u32 g_image = 0;  // the picture that is being drawn
Span g_image_u{};

void restore_image() {
    if (!g_image) return;
    mem::w32(g_image + kFromU, std::bit_cast<u32>(g_image_u.from));
    mem::w32(g_image + kToU, std::bit_cast<u32>(g_image_u.to));
    g_image = 0;
}

// SpriteGraphics::drawImage(const shared_ptr<TextureImage>&, left, top, right, bottom)
void on_draw_image(cpu::Ctx& c) {
    if (!g_scaled) return;
    restore_image();
    const u32 image = mem::r32(c.reg(1));
    if (!image) return;
    g_image = image;
    g_image_u = {std::bit_cast<float>(mem::r32(image + kFromU)), std::bit_cast<float>(mem::r32(image + kToU))};
    const Span u = without_soft_ends(g_image_u, int(mem::r32(image + kImageWidth) * mem::r32(image + kImageScale)));
    mem::w32(image + kFromU, std::bit_cast<u32>(u.from));
    mem::w32(image + kToU, std::bit_cast<u32>(u.to));
}

// AchievementNotificationLayer::onDraw(SpriteGraphics&)
void on_draw(cpu::Ctx& c) {
    if (g_scaled) return;  // the call below
    const u32 layer = c.reg(0), graphics = c.reg(1), width = mem::r32(layer + kWidth);
    const float scale = menu_nav::ui_scale(g_config.screen_h);
    const int units = menu_nav::layout_width(int(width), g_config.screen_h);
    // The two halves of the box have to meet at the edge of a pixel, so exactly in the middle of the screen.
    const float left = (float(int(width)) - float(units) * scale) * 0.5f;
    g_scaled = true;
    cpu::call(g_push, {graphics});
    cpu::call(g_translate, {graphics, std::bit_cast<u32>(left), 0, 0});
    cpu::call(g_scale, {graphics, std::bit_cast<u32>(scale), std::bit_cast<u32>(scale), std::bit_cast<u32>(1.0f)});
    mem::w32(layer + kWidth, u32(units));
    cpu::call(g_draw, {layer, graphics});
    restore_image();
    mem::w32(layer + kWidth, width);
    cpu::call(g_pop, {graphics});
    g_scaled = false;
    cpu::skip_function(c, 0);
}

}  // namespace

bool install() {
    g_draw = elf::find("_ZN28AchievementNotificationLayer6onDrawERN2im14SpriteGraphicsE");
    g_push = elf::find("_ZN2im14SpriteGraphics4pushEv");
    g_pop = elf::find("_ZN2im14SpriteGraphics3popEv");
    g_translate = elf::find("_ZN2im14SpriteGraphics9translateEfff");
    g_scale = elf::find("_ZN2im14SpriteGraphics5scaleEfff");
    const u32 draw_image = elf::find("_ZN2im14SpriteGraphics9drawImageERKN5eastl10shared_ptrINS_12TextureImageENS1_9allocatorENS1_17smart_ptr_deleterIS3_EEEEffff");
    if (!g_draw || !draw_image || !g_push || !g_pop || !g_translate || !g_scale) return false;
    if (mem::r32(g_draw + 0x30) != 0xedd47a01) return false;  // VLDR s15, [r4, #4]   the width
    if (mem::r32(draw_image + 0x3c) != 0xed928a02 || mem::r32(draw_image + 0x40) != 0xed939a03) return false;  // VLDR from +8 and +0x14
    return cpu::hook_entry(draw_image, "SpriteGraphics::drawImage", on_draw_image) &&
           cpu::hook_entry(g_draw, "AchievementNotificationLayer::onDraw", on_draw);
}

}  // namespace achievement_popup
