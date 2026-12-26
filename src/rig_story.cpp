#include "rig_story.h"

#include <array>
#include <atomic>
#include <string>
#include <string_view>

#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "log.h"
#include "story_info.h"
#include "survival_mode.h"

namespace rig_story {
namespace {

// Hud: world +4, tutorial state +0x3cc (0 none, 1 about to start, 2 shown, 3 going), RIG layout +0x1354 (see
// rig_credits.cpp).
constexpr u32 kHudWorld = 0x4u, kHudTutorialState = 0x3ccu, kHudRigLayout = 0x1354u, kLayoutSize = 0x2cu;
constexpr u32 kTutorialShown = 2u;
constexpr std::size_t kMaxText = 255;
u32 fn_in_rig = 0, fn_set_text = 0, fn_assign = 0;
std::atomic<bool> g_layout_added{false};

struct Text {
    const char* entity;
    u32 name = 0, value = 0;  // guest copies, made once
};
std::array<Text, 3> g_texts = {{{"PORT_CHAPTER_NUMBER"}, {"PORT_CHAPTER_TITLE"}, {"PORT_OBJECTIVE"}}};
u32 g_buffer = 0;

// UTF-8 to the game's UTF-16. Its texts only use characters of the basic plane.
std::size_t to_guest(std::string_view text) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < text.size() && n < kMaxText;) {
        const auto byte = [&](std::size_t at) { return at < text.size() ? u32(u8(text[at])) : 0u; };
        const u32 c = byte(i);
        const std::size_t length = c < 0x80 ? 1 : c < 0xe0 ? 2 : 3;
        const u32 code = length == 1 ? c : length == 2 ? (c & 0x1f) << 6 | (byte(i + 1) & 0x3f)
                                                        : (c & 0x0f) << 12 | (byte(i + 1) & 0x3f) << 6 | (byte(i + 2) & 0x3f);
        mem::w16(g_buffer + u32(2 * n++), u16(code));
        i += length;
    }
    return n;
}

bool prepare() {
    if (g_buffer) return true;
    for (Text& text : g_texts) {
        const std::string_view entity = text.entity;
        text.name = mem::data_alloc(u32(entity.size() * 2 + 2));
        for (std::size_t i = 0; i <= entity.size(); ++i) mem::w16(text.name + u32(2 * i), i < entity.size() ? u16(entity[i]) : u16(0));
        if (!(text.value = guest::wstring(" "))) return false;
    }
    g_buffer = mem::data_alloc(u32(kMaxText * 2 + 2));
    return true;
}

void on_hud_update(cpu::Ctx& c) {
    const u32 hud = c.reg(0);
    if (!g_layout_added || !(cpu::call(fn_in_rig, {hud}) & 0xff) || !mem::range_mapped(hud, kHudRigLayout + 4)) return;
    const u32 layout = mem::r32(hud + kHudRigLayout);
    if (!layout || !mem::range_mapped(layout, kLayoutSize) || !prepare()) return;
    std::array<std::string, 3> values;
    // Survival has neither, and its own line at the top. Tutorials cover the same place for a while.
    if (!survival::is_active() && mem::r32(hud + kHudTutorialState) < kTutorialShown) {
        const story::Chapter chapter = story::chapter();
        values = {chapter.number, chapter.title, story::objective(mem::r32(hud + kHudWorld))};
    }
    for (std::size_t i = 0; i < values.size(); ++i) {
        const u32 end = g_buffer + u32(2 * to_guest(values[i]));
        mem::w16(end, 0);
        cpu::call(fn_assign, {g_texts[i].value, g_buffer, end});
        cpu::call(fn_set_text, {layout, g_texts[i].name, g_texts[i].value});
    }
}

}  // namespace

void layout_added() { g_layout_added = true; }

bool install() {
    const u32 update = elf::find("_ZN3Hud8onUpdateEi"), draw_tutorial = elf::find("_ZN3Hud21renderTutorialGestureERN2im14SpriteGraphicsE");
    fn_in_rig = elf::find("_ZNK3Hud7isInRigEv");
    fn_set_text = elf::find("_ZN2im6layout6Layout14setMutableTextEPKwRKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    fn_assign = elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE6assignEPKwS5_");
    if (update != mem::ELF_BASE + 0x74364 || draw_tutorial != mem::ELF_BASE + 0x69fc0 || !fn_in_rig || !fn_set_text || !fn_assign ||
        mem::r32(draw_tutorial) != 0xe59033cc) {  // ldr r3, [r0, #0x3cc]: tutorial state
        LOGW("RIG story: unsupported game layout; chapter and objective are not shown");
        return false;
    }
    return cpu::hook_entry(update, "Hud::onUpdate (RIG story)", on_hud_update);
}

}  // namespace rig_story
