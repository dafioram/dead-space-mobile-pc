#include "survival_hud.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string_view>

#include "config.h"
#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "log.h"
#include "memory.h"
#include "objects.h"
#include "survival_hud_policy.h"

namespace survival_hud {
namespace {

// WidgetHandler
constexpr u32 kWidth = 0x04, kHeight = 0x08, kPack = 0x68, kLayout = 0x74;
// im::layout::Layout: the entities (shared pointers, 12 bytes each), the ID and how visible it is
constexpr u32 kEntities = 0x00, kId = 0x10, kLayoutAlpha = 0x24;
// im::layout::Entity and what derives from it
constexpr u32 kVertices = 0x04, kScaleX = 0x20, kScaleY = 0x24, kScaled = 0x28, kVisible = 0x54, kSubLayout = 0x6c, kAlpha = 0x70,
              kColor = 0x74, kDrawSlot = 0x0c;
constexpr u32 kVertexSize = 0x18, kVertexAnchorX = 0x08, kVertexAnchorOffsetX = 0x10;
// im::SpriteGraphics: the end of its stack of attributes, and the font in one of them
constexpr u32 kAttributes = 0x20, kAttributeSize = 0x44, kFont = 0x1c;
constexpr u32 kHudWorld = 0x04;
constexpr u32 kAlphaBlend = 0x40;
constexpr u32 kAlignCenter = 1, kAlignMiddle = 2;
constexpr u32 kDrawAll = 0xff;
constexpr u32 kMinPointer = 0x1000;
constexpr std::size_t kMaxText = 24;
// The lowest line of the display is the word "Credits", which ends here in the layout's units (of 320 for the screen).
constexpr float kBottom = 66.0f, kLayoutHeight = 320.0f;

struct Functions {
    u32 layout_data, get_layout, get_entity, set_text, push_appearance, pop_appearance, set_blending, set_color, draw_string, fonts, get_font;
} fn;

std::function<Snapshot()> g_snapshot;
std::mutex g_mu;  // hooks add to the display, the drawing reads it
Display g_display;

// The pieces of the page, looked up once for each level
struct Page {
    bool tried = false, ok = false;
    u32 clock = 0, combo = 0, credits = 0;  // sublayouts
    u32 clock_text = 0, add_base = 0, add_text = 0;
    u32 number = 0, number_base = 0, bar_base = 0, bar = 0;
    u32 credits_word = 0, credits_text = 0;
    u32 clock_page = 0, combo_page = 0, credits_page = 0;
} g_page;
struct TextEntity {
    const char* name;
    u32 at = 0;
    std::string shown{};
} g_time_text{"AMOUNT_TIME"}, g_added_text{"AMOUNT_ADD"}, g_combo_text{"TEXT_COMBO"}, g_credits_text{"AMOUNT_CREDITS"};
float g_layout_width = 0, g_layout_height = kLayoutHeight;  // of the whole screen

u32 bits(float v) {
    u32 b;
    std::memcpy(&b, &v, 4);
    return b;
}

// The game's color order is 0xAABBGGRR.
u32 game_color(u32 argb) { return (argb & 0xff00ff00u) | (argb >> 16 & 0xffu) | (argb & 0xffu) << 16; }

// One string object of the game, used again for every text. The game copies what it keeps.
u32 text_object(std::string_view text) {
    static const u32 object = guest::wstring(std::string(kMaxText, ' '));
    if (!object) return 0;
    const u32 begin = mem::r32(object), n = u32(std::min(text.size(), kMaxText));
    for (u32 i = 0; i < n; ++i) mem::w16(begin + i * 2, u16(u8(text[i])));
    mem::w16(begin + n * 2, 0);
    mem::w32(object + 4, begin + n * 2);
    return object;
}

u32 name_text(const char* name) {
    const std::size_t n = std::strlen(name);
    const u32 at = mem::heap_alloc(u32(n * 2 + 2));
    for (std::size_t i = 0; i <= n; ++i) mem::w16(at + u32(i * 2), u16(u8(name[i])));
    return at;
}

// Gives back one reference of an eastl::shared_ptr that the game returned. Its layouts are never the last one's.
void release(u32 shared) {
    const u32 count = mem::r32(shared + 4);
    if (count < kMinPointer) return;
    for (const u32 at : {count + 4, count + 8}) mem::w32(at, mem::r32(at) - 1);
}

u32 entity(u32 layout, const char* name) {
    if (layout < kMinPointer) return 0;
    static const u32 out = mem::data_alloc(16, 8);
    std::memset(mem::host(out), 0, 16);
    const u32 text = name_text(name);
    cpu::call(fn.get_entity, {out, layout, text});
    mem::heap_free(text);
    const u32 found = mem::r32(out);
    if (found) release(out);
    return found;
}

void find_page() {
    Page& p = g_page;
    p = {};
    p.tried = true;
    for (TextEntity* text : {&g_time_text, &g_added_text, &g_combo_text, &g_credits_text}) text->shown.clear();
    static const u32 out = mem::data_alloc(16, 8);
    static const u32 id = guest::wstring("HUD_RIG_SURVIVAL");
    std::memset(mem::host(out), 0, 16);
    cpu::call(fn.get_layout, {out, cpu::call(fn.layout_data, {}), id});
    const u32 page = mem::r32(out);
    if (page) release(out);
    const auto piece = [&](const char* name, u32& layout) {
        const u32 sub = entity(page, name);
        layout = sub ? mem::r32(sub + kSubLayout) : 0;
        return sub;
    };
    p.clock = piece("TIME_BASE", p.clock_page);
    p.combo = piece("COMBO_BASE", p.combo_page);
    p.credits = piece("CREDITS_BASE", p.credits_page);
    p.clock_text = entity(p.clock_page, g_time_text.name);
    p.add_base = entity(p.clock_page, "BASE_ADD");
    p.add_text = entity(p.clock_page, g_added_text.name);
    p.number = entity(p.combo_page, g_combo_text.name);
    p.number_base = entity(p.combo_page, "BASE");
    p.bar_base = entity(p.combo_page, "BASE_COOLDOWN");
    if (const u32 bar = entity(p.combo_page, "COOLDOWN_BAR")) {
        const u32 layout = mem::r32(bar + kSubLayout);
        const u32 first = layout ? mem::r32(layout + kEntities) : 0;
        p.bar = first ? mem::r32(first) : 0;
    }
    p.credits_word = entity(p.credits_page, "CREDITS");
    p.credits_text = entity(p.credits_page, g_credits_text.name);
    p.ok = p.clock && p.combo && p.credits && p.clock_text && p.add_base && p.add_text && p.number && p.number_base && p.bar_base && p.bar &&
           p.credits_word && p.credits_text;
    if (!p.ok) LOGW("survival display: the game's layouts have no complete HUD_RIG_SURVIVAL");
}

void show(u32 at, bool visible) { mem::w8(at + kVisible, visible ? 1 : 0); }
void scale(u32 at, float by) {
    mem::w32(at + kScaleX, bits(by));
    mem::w32(at + kScaleY, bits(by));
    mem::w8(at + kScaled, 1);
}
void set_text(u32 layout, TextEntity& entity, const std::string& text) {
    if (entity.shown == text) return;
    if (!entity.at) entity.at = name_text(entity.name);  // lives as long as the program does
    cpu::call(fn.set_text, {layout, entity.at, text_object(text)});
    entity.shown = text;
}

void fill(const Snapshot& s, const Display& d, float visible) {
    const Page& p = g_page;

    set_text(p.clock_page, g_time_text, survival_core::format_time(s.clock_ms));
    show(p.clock_text, clock_visible(s.timed, s.clock_ms, SDL_GetTicks()));
    const int added = d.time();
    show(p.add_base, added > 0);
    show(p.add_text, added > 0);
    if (added > 0) set_text(p.clock_page, g_added_text, seconds_text(added));

    const float left = std::clamp(float(s.combo_ms) / float(Combo::kComboWindowMs), 0.0f, 1.0f);
    const ComboLook look = combo_look(s.combo, d.pulse());
    const u32 color = game_color(combo_color(s.combo, d.pulse()));
    if (s.combo > 0) set_text(p.combo_page, g_combo_text, std::to_string(s.combo));
    show(p.number, s.combo > 0);
    show(p.number_base, s.combo > 0);
    show(p.bar_base, left > 0);
    show(p.bar, left > 0);
    // The bar's right edge, as a part of its full width
    const u32 edge = mem::r32(p.bar + kVertices) + kVertexSize;
    mem::w32(edge + kVertexAnchorOffsetX, bits(left - objs::rf(edge + kVertexAnchorX)));
    for (const u32 at : {p.number, p.bar}) {
        scale(at, at == p.number ? look.number_scale : look.bar_scale);
        mem::w32(at + kColor, color);
    }

    const int credits = d.credits();
    show(p.credits_word, credits > 0);
    show(p.credits_text, credits > 0);
    if (credits > 0) {
        set_text(p.credits_page, g_credits_text, "+" + std::to_string(credits));
        for (const u32 at : {p.credits_word, p.credits_text}) mem::w32(at + kColor, game_color(d.credits_color()));
    }

    for (const u32 at : {p.clock_text, p.add_base, p.add_text, p.number_base, p.bar_base, p.credits_word, p.credits_text})
        mem::w32(at + kAlpha, bits(visible));
    for (const u32 at : {p.number, p.bar}) mem::w32(at + kAlpha, bits(visible * look.alpha));
}

bool is_rig(u32 layout) {
    static constexpr std::u16string_view kName = u"HUD_RIG";
    const u32 begin = mem::r32(layout + kId), end = mem::r32(layout + kId + 4);
    if (begin < kMinPointer || end - begin != kName.size() * 2) return false;
    for (std::size_t i = 0; i < kName.size(); ++i) {
        if (mem::r16(begin + u32(i * 2)) != kName[i]) return false;
    }
    return true;
}

// WidgetHandler::drawWidgets(SpriteGraphics&), which its onDraw calls after the layout
void on_draw_widgets(cpu::Ctx& c) {
    const u32 handler = c.reg(0), graphics = c.reg(1);
    const u32 layout = mem::r32(handler + kLayout);
    if (layout < kMinPointer || !is_rig(layout)) return;
    const Snapshot s = g_snapshot();
    if (!s.active) return;
    if (!g_page.tried) find_page();
    if (!g_page.ok) return;
    const float width = float(int(mem::r32(handler + kWidth))), height = float(int(mem::r32(handler + kHeight)));
    if (width <= 0 || height <= 0) return;
    g_layout_width = width;
    g_layout_height = height;
    {
        std::lock_guard lk(g_mu);
        fill(s, g_display, objs::rf(layout + kLayoutAlpha));
    }
    for (const u32 piece : {g_page.clock, g_page.combo, g_page.credits}) {
        const u32 draw = mem::r32(mem::r32(piece) + kDrawSlot);
        cpu::call(draw, {piece, graphics, handler + kPack, 0u, 0u, bits(width), bits(height), kDrawAll});
    }
}

// Sets the font of the attributes on top of the stack, which hold a reference to it.
void use_font(u32 graphics, int size) {
    const u32 font = cpu::call(fn.get_font, {cpu::call(fn.fonts, {}), bits(float(size))});
    const u32 at = mem::r32(graphics + kAttributes) - kAttributeSize + kFont;
    if (font < kMinPointer || mem::r32(font) == mem::r32(at)) return;
    const u32 count = mem::r32(font + 4);
    for (const u32 n : {count + 4, count + 8}) mem::w32(n, mem::r32(n) + 1);
    release(at);  // the attributes below hold the old font too
    mem::w32(at, mem::r32(font));
    mem::w32(at + 4, count);
}

// Hud::renderSubtitle(SpriteGraphics&), before which the iPad game draws these
void on_render_subtitle(cpu::Ctx& c) {
    const u32 hud = c.reg(0), graphics = c.reg(1);
    std::lock_guard lk(g_mu);
    if (g_display.floats().empty() || g_layout_width <= 0 || g_config.screen_w <= 0 || g_config.screen_h <= 0) return;
    // The game finds the place on the screen in pixels, but draws here in the layout's units.
    const float to_x = g_layout_width / float(g_config.screen_w), to_y = g_layout_height / float(g_config.screen_h);
    const u32 world = mem::r32(hud + kHudWorld);
    if (world < kMinPointer) return;
    static const u32 align = [] {
        const u32 at = mem::data_alloc(8, 8);
        mem::w32(at, kAlignCenter);
        mem::w32(at + 4, kAlignMiddle);
        return at;
    }();
    for (const Float& f : g_display.floats()) {
        float x = 0, y = 0;
        if (!f.visible() || !objs::to_screen(world, {f.at.x, f.at.y, f.at.z}, x, y)) continue;
        cpu::call(fn.push_appearance, {graphics});
        cpu::call(fn.set_blending, {graphics, kAlphaBlend});
        use_font(graphics, f.style.size);
        cpu::call(fn.set_color, {graphics, game_color(f.style.color)});
        cpu::call(fn.draw_string, {graphics, text_object(f.text), bits(x * to_x), bits(y * to_y - f.rise), align});
        cpu::call(fn.pop_appearance, {graphics});
    }
}

// Where the object is, if it can be asked
bool place_of(u32 object, Point& at) {
    if (object < kMinPointer || !mem::range_mapped(object, 4)) return false;
    const objs::Vec3 p = objs::pos(object);
    at = {p.x, p.y, p.z};
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

void add_time(Display& d, int ms, u32 object, EnemyKind kind) {
    d.time_added(ms);
    Point at;
    if (ms > 0 && place_of(object, at)) d.add_float(seconds_text(ms), time_style(kind), at);
}

}  // namespace

bool install(std::function<Snapshot()> snapshot) {
    // AbstractColoredEntity::setColor and Layout::setEntityScale store at the offsets used here.
    const u32 set_color = elf::find("_ZN2im6layout21AbstractColoredEntity8setColorENS_5ColorE"),
              set_scale = elf::find("_ZN2im6layout6Layout14setEntityScaleEPKwf"),
              draw_widgets = elf::find("_ZN13WidgetHandler11drawWidgetsERN2im14SpriteGraphicsE"),
              subtitle = elf::find("_ZN3Hud14renderSubtitleERN2im14SpriteGraphicsE");
    fn = {elf::find("_ZN2im6layout10LayoutData11getInstanceEv"),
          elf::find("_ZN2im6layout10LayoutData9getLayoutERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE"),
          elf::find("_ZN2im6layout6Layout9getEntityEPKw"),
          elf::find("_ZN2im6layout6Layout14setMutableTextEPKwRKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE"),
          elf::find("_ZN2im14SpriteGraphics14pushAppearanceEv"),
          elf::find("_ZN2im14SpriteGraphics13popAppearanceEv"),
          elf::find("_ZN2im14SpriteGraphics11setBlendingEi"),
          elf::find("_ZN2im14SpriteGraphics8setColorENS_5ColorE"),
          elf::find("_ZN2im14SpriteGraphics10drawStringERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEEffRKNS_13TextAlignmentE"),
          elf::find("_ZN11FontManager11getInstanceEv"),
          elf::find("_ZN11FontManager14getDefaultFontEf")};
    for (const u32 f : {fn.layout_data, fn.get_layout, fn.get_entity, fn.set_text, fn.push_appearance, fn.pop_appearance, fn.set_blending,
                        fn.set_color, fn.draw_string, fn.fonts, fn.get_font, set_color, set_scale, draw_widgets, subtitle}) {
        if (!f) return false;
    }
    if (mem::r32(set_color) != 0xe5801074u || mem::r32(set_scale + 0x44) != 0xe5c21028u || mem::r32(set_scale + 0x48) != 0xe5825020u) return false;
    g_snapshot = std::move(snapshot);
    return cpu::hook_entry(draw_widgets, "WidgetHandler::drawWidgets", on_draw_widgets) &&
           cpu::hook_entry(subtitle, "Hud::renderSubtitle", on_render_subtitle);
}

void reset() {
    std::lock_guard lk(g_mu);
    g_display.reset();
    g_page = {};
}

void tick(int ms, int combo) {
    std::lock_guard lk(g_mu);
    g_display.tick(ms, combo);
}

void combo_hit(int combo, bool timed, u32 object, EnemyKind kind) {
    std::lock_guard lk(g_mu);
    g_display.hit(combo);
    const int level = level_at(combo);
    if (level < 0) return;
    const auto& reward = Combo::kComboLevels[std::size_t(level)];
    Point at;
    if (timed) add_time(g_display, reward.time_ms, object, kind);
    else if (place_of(object, at)) g_display.add_float("+hp", health_style(level), at);
    g_display.credits_added(reward.credits, credits_color(level));
}

void kill(bool timed, u32 object, EnemyKind kind, int brute_credits, bool quick) {
    std::lock_guard lk(g_mu);
    if (timed) add_time(g_display, survival_core::kill_time_bonus_ms(kind), object, kind);
    g_display.credits_added(brute_credits, quick ? kRed : kOrange);
}

float bottom() { return kBottom / g_layout_height; }

}  // namespace survival_hud
