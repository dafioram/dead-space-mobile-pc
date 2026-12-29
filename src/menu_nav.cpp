#include "menu_nav.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

#include "config.h"
#include "cpu.h"
#include "elf_loader.h"
#include "game_patches.h"
#include "guest_util.h"
#include "hle/gles.h"
#include "input.h"
#include "log.h"
#include "menu_geometry.h"
#include "menu_widget_safety.h"
#include "menu_window_cache.h"
#include "survival_mode.h"

namespace menu_nav {

namespace {

// LayoutButtons that received an UpdateEvent (type 10) in the current / previous game frame.
// Every button of every live layer updates, so the list is filtered by the button's enabled flag
// (+0x24; off for buttons of layers that are hidden or covered, e.g. the HUD under the pause
// menu), its sub-layout's visibility and the screen bounds (off-screen options pages).
struct Seen {
    u64 frame;
    WindowRef window;  // lifetime of the window whose content the button is
};
std::map<u32, Seen> g_seen;  // button -> last update
// ScrollingWindow::onEvent calls in progress (main thread): the window and the caller's return
// address, restored by the return stub. Buttons updated inside belong to that window's content.
struct WindowCall {
    WindowRef window;
    u32 caller;
};
std::vector<WindowCall> g_windows, g_drawing_windows;
WindowCache g_window_views;
u32 g_return_stub = 0;
u32 g_draw_return_stub = 0;
u64 g_frame = 1;
u32 fn_rect = 0;
int g_screen_w = 1, g_screen_h = 1;

u32 g_focus = 0;          // highlighted button
bool g_focus_auto = true;  // it was placed there by the port: a better start may still appear as the screen fades in
u64 g_adjust_frame = 0;    // game frame from which an options row's arrow can be pressed again
float g_fx = -1, g_fy = -1;  // its last centre
int g_repick_tries = 0;   // frames spent waiting for the new page's rows
int g_repick = 0;         // frames until the highlight is placed again (page turning)
bool g_pick_item = false;  // then on the first entry of the list (another tab of the Store)
std::vector<std::string> g_want_focus;  // buttons to highlight next, in order of preference
bool g_keyboard = false;  // highlight shown (a navigation key was used since the last mouse use)
std::function<void(float, float)> g_tap;
std::function<void()> g_quit;

void on_button_event(cpu::Ctx& c) {
    u32 ev = c.reg(1);
    if (mem::r32(ev + 4) == 10) g_seen[c.reg(0)] = {g_frame, g_windows.empty() ? WindowRef{} : g_windows.back().window};
}
void on_button_destroyed(cpu::Ctx& c) {
    u32 button = c.reg(0);
    g_seen.erase(button);  // retire before the guest releases its layout/entity references
    if (g_focus == button) g_focus = 0;
}

struct WidgetMemory {
    bool readable(u32 address, size_t size) const {
        static_assert(mem::PAGE_SIZE == kGuestPageSize);
        return readable_guest_range(address, size, mem::is_mapped);
    }
    u32 read32(u32 address) const { return mem::r32(address); }
    u8 read8(u32 address) const { return mem::r8(address); }
};
// The game's other scrolling windows, for the mouse wheel. One that shows something else instead of its list
// (a wallpaper opened full screen) does not pass its events on, so it does not count as open.
struct WheelWindow {
    const char *window_class, *panel_class;
    bool across;       // scrolls sideways
    u32 entries;       // the panel's vector of 12-byte entries, one of which is a notch; 0 = text
    u32 vtable = 0, panel_vtable = 0;
    u32 address = 0;   // the open one
    u64 frame = 0;     // when it was last updated
};
WheelWindow g_wheel_windows[] = {
    {"_ZTV18AchievementsWindow", "_ZTV17AchievementsPanel", false, 0x5c},
    {"_ZTV15WallpaperWindow", "_ZTV14WallpaperPanel", true, 0x60},
    {"_ZTV19ScrollingTextWindow", "_ZTV9TextPanel", false, 0},  // help, about, credits, agreements
};
constexpr int kTextNotch = 40;  // layout units
void on_window_event(cpu::Ctx& c) {
    const u32 vtable = mem::r32(c.reg(0));
    for (auto& w : g_wheel_windows)
        if (w.vtable && w.vtable == vtable) w.address = c.reg(0), w.frame = g_frame;
    g_windows.push_back({g_window_views.observe(c.reg(0), g_frame), c.lr()});
    c.set_reg(14, g_return_stub);  // the window's onEvent returns through on_window_return
}
void on_window_return(cpu::Ctx& c) {
    if (g_windows.empty()) return;
    c.set_reg(14, g_windows.back().caller);  // the stub's BX LR continues at the real caller
    g_windows.pop_back();
}
// Content offset and visible area of a ScrollingWindow, in layout units: a touch at screen x
// reaches content at x - rect.x - scroll (ScrollingWindow::onEvent). view->rect is already
// aligned in screen layout coordinates by ScrollingWindow::draw.
bool window_view(WindowRef owner, float& ox, float& oy, float r[4]) {
    const auto* view = g_window_views.find(owner, g_frame);
    if (!view) return false;
    window_content_view(*view, ox, oy, r);
    return true;
}
// The entries of the store's list (rows, scrolling vertically) and of the bench's list (pictures, side
// by side) are not buttons: their panel hit-tests touches itself. Each one drawn in a frame is noted
// with the place it was drawn at (layout units, scrolling included), so it can be highlighted and
// tapped like a button.
struct Item {
    u64 frame;
    WindowRef window;
    float x, y, pw, ph;  // where it was drawn; width and height of its panel
    bool across;         // laid out side by side (bench)
};
std::map<u32, Item> g_items;
void note_item(cpu::Ctx& c, bool across) {
    // A draw, not the most recent panel event, establishes the item's owner.
    // A new store can draw before its panel has received its first event.
    if (g_drawing_windows.empty()) return;
    WindowRef owner = g_drawing_windows.back().window;
    const auto* view = g_window_views.find(owner, g_frame);
    if (!view || view->frame != g_frame) return;
    float v[4];
    const u32 bits[4] = {c.reg(3), mem::r32(c.reg(13)), mem::r32(c.reg(13) + 4), mem::r32(c.reg(13) + 8)};
    std::memcpy(v, bits, 16);
    for (float value : v)
        if (!std::isfinite(value)) return;
    g_items[c.reg(0)] = {g_frame, owner, v[0], v[1], v[2], v[3], across};
}
void on_store_item_draw(cpu::Ctx& c) { note_item(c, false); }
void on_bench_item_draw(cpu::Ctx& c) { note_item(c, true); }
void on_window_draw(cpu::Ctx& c) {
    g_drawing_windows.push_back({g_window_views.observe(c.reg(0), g_frame), c.lr()});
    c.set_reg(14, g_draw_return_stub);
}
void on_window_draw_return(cpu::Ctx& c) {
    if (g_drawing_windows.empty()) return;
    c.set_reg(14, g_drawing_windows.back().caller);
    g_drawing_windows.pop_back();
}
void on_window_clip(cpu::Ctx& c) {
    // Checked site in ScrollingWindow::draw, after native getWindowRect and
    // alignment, immediately before setClip. Copy its real result while alive.
    if (g_drawing_windows.empty() || g_drawing_windows.back().window.address != c.reg(5)) return;
    WindowView view;
    view.owner = g_drawing_windows.back().window;
    view.frame = g_frame;
    std::memcpy(view.rect.data(), mem::host(c.reg(6)), 16);
    u32 win = view.owner.address;
    view.scroll_x = s32(mem::r32(win + 0x9c));
    view.scroll_y = s32(mem::r32(win + 0xa0));
    view.panel = mem::r32(win + 0x7c);
    view.vtable = mem::r32(win);
    if (!g_window_views.capture(view)) LOGW("menu navigation: invalid native window draw snapshot %08x", win);
}
void on_item_destroyed(cpu::Ctx& c) {
    g_items.erase(c.reg(0));
    if (g_focus == c.reg(0)) g_focus = 0;
}
void on_window_destroyed(cpu::Ctx& c) {
    u32 win = c.reg(0);
    g_window_views.retire(win);
    for (auto it = g_items.begin(); it != g_items.end();)
        if (it->second.window.address == win) {
            if (g_focus == it->first) g_focus = 0;
            it = g_items.erase(it);
        } else ++it;
    for (auto it = g_seen.begin(); it != g_seen.end();)
        if (it->second.window.address == win) {
            if (g_focus == it->first) g_focus = 0;
            it = g_seen.erase(it);
        } else ++it;
}
// Size of an entry: its panel's extent across the list, the distance to the next entry along it
void item_size(const Item& it, float& w, float& h) {
    float pitch = 1e9f;
    for (auto& [o, other] : g_items) {
        if (other.frame + 1 < g_frame || other.window != it.window || other.across != it.across) continue;
        float d = std::fabs(it.across ? other.x - it.x : other.y - it.y);
        if (d > 1.0f) pitch = std::min(pitch, d);
    }
    if (pitch > 1e8f) pitch = it.across ? 138.0f : 27.0f;  // (a single entry: the game's layouts)
    w = it.across ? pitch : it.pw - 24.0f;  // (the store's scroll bar is at the right)
    h = it.across ? it.ph : pitch;
}
// The part of the screen the list's window shows, in the same units
bool item_view(const Item& item, float r[4]) {
    const auto* view = g_window_views.find(item.window, g_frame);
    if (!view || view->frame != item.frame) return false;
    std::copy(view->rect.begin(), view->rect.end(), r);
    return r[2] > 1.0f && r[3] > 1.0f;
}
// 1 when all of the entry is in view, 0 when it is cut off or scrolled out
bool item_in_view(const Item& it) {
    float r[4], w, h;
    if (!item_view(it, r)) return false;  // no owner/geometry yet, not an unclipped list
    item_size(it, w, h);
    return it.across ? it.x > r[0] - 3 && it.x + w < r[0] + r[2] + 3 : it.y > r[1] - 3 && it.y + h < r[1] + r[3] + 3;
}

std::string wname(u32 ws) {
    std::string s;
    for (u32 p = mem::r32(ws), e = mem::r32(ws + 4); p && p < e && s.size() < 64; p += 2) s += char(mem::r16(p));
    return s;
}

std::vector<Button> all_buttons() {
    std::vector<Button> out;
    static u32 rect = mem::heap_alloc(16, 8);
    float k = ui_scale(g_screen_h);  // layout units -> pixels
    for (auto it = g_seen.begin(); it != g_seen.end(); ) {
        u32 b = it->first;
        const Seen& seen = it->second;
        if (seen.frame + 1 < g_frame) {
            it = g_seen.erase(it);
            continue;
        }
        // Upstream PR #12's ordering matters: do not ask a disabled/detached
        // button for geometry. Check mapped ranges before host reads as well.
        WidgetMemory memory;
        ButtonQueryState state = button_query_state(b, memory);
        if (state == ButtonQueryState::discard) {
            it = g_seen.erase(it);
            continue;
        }
        if (state == ButtonQueryState::inactive) {
            ++it;
            continue;
        }
        ++it;

        cpu::call(fn_rect, {rect, b});
        float r[4];
        std::memcpy(r, mem::host(rect), 16);
        if (seen.window.address) {
            float ox, oy, w[4];
            if (!window_view(seen.window, ox, oy, w)) continue;
            r[0] += ox;
            r[1] += oy;
            // only the part of the content the window shows (other options pages are hidden)
            float cx = r[0] + r[2] * 0.5f, cy = r[1] + r[3] * 0.5f;
            if (cx < w[0] || cx > w[0] + w[2] || cy < w[1] || cy > w[1] + w[3]) continue;
        }
        out.push_back({b, wname(b + 0x10), int(r[0] * k), int(r[1] * k), int(r[2] * k), int(r[3] * k), seen.window.address != 0});
        out.back().selected = mem::r32(b + 0x64) == 4;
    }
    for (auto& [o, it] : g_items) {
        if (it.frame + 1 < g_frame || !item_in_view(it)) continue;
        float w, h;
        item_size(it, w, h);
        Button b{o, wname(o + 0x10), int(it.x * k), int(it.y * k), int(w * k), int(h * k), false};
        b.item = true;
        out.push_back(b);
    }
    return out;
}

// The list entry after `from` (dir +1) or before it (-1), in view or not; 0 at the end of the list
u32 next_item(u32 from, int dir) {
    auto f = g_items.find(from);
    if (f == g_items.end()) return 0;
    u32 best = 0;
    float bd = 1e9f;
    for (auto& [o, it] : g_items) {
        if (it.frame + 1 < g_frame || it.window != f->second.window || it.across != f->second.across) continue;
        float d = (it.across ? it.x - f->second.x : it.y - f->second.y) * float(dir);
        if (d > 1.0f && d < bd) bd = d, best = o;
    }
    return best;
}
// After options_wheel: the page is drawn at its new place from the next frame on, but the next row is wanted now
void sync_window_scroll(u32 button) {
    const auto it = g_seen.find(button);
    if (it == g_seen.end() || !it->second.window.address) return;
    const auto* view = g_window_views.find(it->second.window, g_frame);
    if (!view) return;
    WindowView moved = *view;
    moved.scroll_y = s32(mem::r32(moved.owner.address + 0xa0));
    g_window_views.capture(moved);
}
// Scrolls the list so that the entry is in view (it is drawn there from the next frame on)
void scroll_to_item(u32 obj) {
    auto found = g_items.find(obj);
    if (found == g_items.end()) return;
    Item& it = found->second;
    float r[4], w, h;
    if (!item_view(it, r)) return;
    const auto* view = g_window_views.find(it.window, g_frame);
    WidgetMemory memory;
    u32 win = it.window.address;
    // Scrolling still uses the native live window. Mapping alone is not enough:
    // require its tracked generation, current draw, vtable and panel identity.
    if (!view || !memory.readable(win, 0xa4) || mem::r32(win) != view->vtable ||
        mem::r32(win + 0x7c) != view->panel) return;
    item_size(it, w, h);
    float lo = it.across ? r[0] : r[1], hi = lo + (it.across ? r[2] : r[3]), at = it.across ? it.x : it.y, len = it.across ? w : h;
    float d = at < lo ? lo - at : at + len > hi ? hi - (at + len) : 0.0f;
    if (d == 0.0f) return;
    const u32 field = win + (it.across ? 0x9c : 0xa0);
    s32 scroll = s32(mem::r32(field)) + s32(std::lround(d));
    mem::w32(field, u32(scroll));
    WindowView moved = *view;
    (it.across ? moved.scroll_x : moved.scroll_y) = scroll;
    g_window_views.capture(moved);
    for (auto& [o, other] : g_items)  // (so that the highlight and the tap are right at once)
        if (other.window == it.window && other.across == it.across) (it.across ? other.x : other.y) += d;
}

// Every entry of the list that this one belongs to, along the list, and the part of it that is shown
std::vector<ListEntry> list_entries(const Item& list, float& lo, float& hi) {
    std::vector<ListEntry> entries;
    float r[4];
    if (!item_view(list, r)) return entries;
    lo = list.across ? r[0] : r[1], hi = lo + (list.across ? r[2] : r[3]);
    for (auto& [o, it] : g_items) {
        if (it.frame != list.frame || it.window != list.window || it.across != list.across) continue;
        float w, h;
        item_size(it, w, h);
        entries.push_back({o, it.across ? it.x : it.y, it.across ? w : h});
    }
    return entries;
}

std::vector<Button> usable();
// Mouse wheel in the store or at the bench: scrolls the list by one entry a notch. False without a list.
bool wheel_list(int notches) {
    const auto v = usable();
    const auto shown = std::find_if(v.begin(), v.end(), [](const Button& b) { return b.item; });
    if (shown == v.end() || !g_items.count(shown->obj)) return false;
    const Item list = g_items[shown->obj];
    for (int i = std::min(std::abs(notches), 5); i > 0; i--) {
        float lo = 0, hi = 0;
        const auto entries = list_entries(list, lo, hi);
        const u32 to = wheel_target(entries, lo, hi, notches < 0 ? 1 : -1);
        if (!to) break;
        scroll_to_item(to);
    }
    return true;
}

// Mouse wheel over one of g_wheel_windows, within the limits the game itself uses. False when none is open.
bool wheel_window(int notches) {
    static const u32 fn_window_rect = elf::find("_ZN15ScrollingWindow13getWindowRectEv");
    static const u32 rect = mem::heap_alloc(16);
    for (const auto& w : g_wheel_windows) {
        if (!w.address || w.frame + 1 < g_frame || mem::r32(w.address) != w.vtable || !fn_window_rect) continue;
        const u32 panel = mem::r32(w.address + 0x7c);
        if (!panel || mem::r32(panel) != w.panel_vtable) continue;
        const int count = w.entries ? int(mem::r32(panel + w.entries + 4) - mem::r32(panel + w.entries)) / 12 : 0;
        if (w.entries && count <= 0) continue;
        const int length = s32(guest::vcall(panel, w.across ? 0x28 : 0x2c));  // the panel's getWidth / getHeight
        cpu::call(fn_window_rect, {rect, w.address});
        float shown;
        const u32 bits = mem::r32(rect + (w.across ? 8 : 12));
        std::memcpy(&shown, &bits, 4);
        const u32 scroll = w.address + (w.across ? 0x9c : 0xa0);
        const int lowest = -std::max(0, length - int(shown)), notch = w.entries ? length / count : kTextNotch;
        mem::w32(scroll, u32(std::clamp(s32(mem::r32(scroll)) + notches * notch, lowest, 0)));
        return true;
    }
    return false;
}

// Buttons the player can use right now
std::vector<Button> usable() {
    std::vector<Button> out;
    bool options = patches::options_open();
    for (auto& b : all_buttons()) {
        if (b.item || b.virt) {
            out.push_back(b);
            continue;
        }
        u32 sub = mem::r32(b.obj + 0x38);
        if (!mem::r8(b.obj + 0x24) || (sub && !mem::r8(sub + 0x54))) continue;  // disabled / hidden
        // the options screens' side arrows are for the mouse: Left / Right belong to the option rows, and
        // LB / RB and Page Up / Down turn pages
        if (options && b.name.rfind("BTN_ARROW_", 0) == 0) continue;
        // title screen: invisible links to EA's other games / store
        if (b.name == "BTN_DS" || b.name == "BTN_EA") continue;
        if (b.w <= 0 || b.h <= 0) continue;
        float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f;
        if (cx < 0 || cy < 0 || cx > g_screen_w || cy > g_screen_h) continue;  // off screen
        out.push_back(b);
    }
    // Survival / Chapter Select: Left / Right past the cards turns the page, so the page arrows take the
    // highlight only when every card on the page is locked
    const auto starts = [](const Button& b, const char* prefix) { return b.name.rfind(prefix, 0) == 0; };
    if (survival::select_screen_open() &&
        std::any_of(out.begin(), out.end(), [&](const Button& b) { return starts(b, "BTN_CARD_"); }))
        out.erase(std::remove_if(out.begin(), out.end(), [&](const Button& b) { return starts(b, "BTN_PAGE_"); }), out.end());
    // Quit is port artwork, not a guest widget. Use the same bottom-bar geometry
    // as its layout patch, and expose it only while the four main-menu buttons work.
    int main_buttons = 0;
    for (auto& b : out) main_buttons += b.name == "BTN_PLAY" || b.name == "BTN_OPTIONS" || b.name == "BTN_EXTRAS" || b.name == "BTN_INFO";
    if (main_buttons == 4 && patches::main_menu_quit_added()) {
        float k = ui_scale(g_screen_h), w = g_screen_w / k;
        auto r = main_menu_bar(w).quit_rect(g_screen_h / k);
        Button q{1, "BTN_QUITGAME", int(r.x * k), int(r.y * k), int(r.w * k), int(r.h * k), false};
        q.virt = true;
        out.push_back(q);
    }
    // the lists stay drawn (faded out) under a confirmation dialog: their entries count only while
    // their screen's own Back button is in use
    bool back = false;
    for (auto& b : out) back |= !b.item && b.name == "BTN_BACK";
    if (!back) out.erase(std::remove_if(out.begin(), out.end(), [](const Button& b) { return b.item; }), out.end());
    return out;
}

// What the highlight moves between: the usable buttons, with an options row counting as one
std::vector<Button> targets() { return patches::options_open() ? merge_option_rows(usable()) : usable(); }

void set_focus(const Button* b) {
    if (!b) return;
    const bool moved = g_focus != b->obj;
    g_focus = b->obj;
    g_fx = b->x + b->w * 0.5f;
    g_fy = b->y + b->h * 0.5f;
    // a list entry is selected as the highlight reaches it (its details show, as when it is touched);
    // one that is selected already (state 4) is left alone: touching it again is the same as the
    // Purchase / Upgrade button, which is what the confirm key then does
    if (moved && b->item && g_tap && mem::r32(b->obj + 0x64) != 4) g_tap(g_fx, g_fy);
}

// The Bench's guns, a page further (dir +1) or back (-1), with the highlight on the first one shown
void page_bench(int dir) {
    const auto v = usable();
    const auto shown = std::find_if(v.begin(), v.end(), [](const Button& b) { return b.item; });
    if (shown == v.end() || !g_items.count(shown->obj) || !g_items[shown->obj].across) return;
    float lo = 0, hi = 0;
    const auto entries = list_entries(g_items[shown->obj], lo, hi);
    const ListPage page = list_page(entries, lo, hi, dir);
    if (!page.first) return;
    scroll_to_item(page.scroll_to);
    set_focus(find(targets(), page.first));
    g_focus_auto = false;
    g_keyboard = true;
}

void install_window_tracking(const std::string& draw) {
    // Store/bench destructors inline ScrollingWindow cleanup. The base hooks
    // alone would miss them. Retire before any geometry/item references go away.
    const struct {
        const char* symbol;
        u32 image_offset, hook_offset, first, second;
        cpu::HleFn handler;
    } hooks[] = {
        {"_ZN15ScrollingWindowD1Ev", 0xe2274, 0x10, 0xe2843b02, 0xe480307c, on_window_destroyed},
        {"_ZN15ScrollingWindowD2Ev", 0xe23e8, 0x10, 0xe2843b02, 0xe480307c, on_window_destroyed},
        {"_ZN11StoreWindowD1Ev", 0xa6b30, 0x0c, 0xe2833040, 0xe1a04000, on_window_destroyed},
        {"_ZN11BenchWindowD1Ev", 0x93220, 0x14, 0xe7953003, 0xe2833008, on_window_destroyed},
        {"_ZN11BenchWindowD0Ev", 0x93ae8, 0x14, 0xe7953003, 0xe2833008, on_window_destroyed},
        {"_ZN9StoreItemD1Ev", 0xa730c, 0x0c, 0xe28330e8, 0xe1a04000, on_item_destroyed},
        {"_ZN9BenchItemD1Ev", 0x93d60, 0x0c, 0xe28330b8, 0xe1a04000, on_item_destroyed},
    };
    u32 method = elf::find(("_ZN15ScrollingWindow" + draw).c_str());
    u32 clip = method + 0x50;
    bool valid = method == mem::ELF_BASE + 0xdbac4 && mem::r32(method) == 0xe92d40f0 &&
                 mem::r32(method + 4) == 0xe24dd024 && mem::r32(clip) == 0xe1a01006 && mem::r32(clip + 4) == 0xe1a00004;
    for (const auto& hook : hooks) {
        u32 function = elf::find(hook.symbol), site = function + hook.hook_offset;
        valid = valid && function == mem::ELF_BASE + hook.image_offset &&
                mem::r32(site) == hook.first && mem::r32(site + 4) == hook.second;
    }
    if (!valid) {
        LOGW("menu navigation: window lifetime/draw sites unsupported; scrolling navigation unavailable");
        return;
    }
    for (const auto& hook : hooks)
        if (!cpu::hook_entry(mem::ELF_BASE + hook.image_offset + hook.hook_offset, hook.symbol, hook.handler)) {
            LOGW("menu navigation: cannot install window/item lifetime hook %s", hook.symbol);
            return;
        }
    g_draw_return_stub = cpu::register_hle("ScrollingWindow::draw return", on_window_draw_return);
    if (!cpu::hook_entry(clip, "ScrollingWindow native clip", on_window_clip) ||
        !cpu::hook_entry(method, "ScrollingWindow::draw", on_window_draw)) {
        LOGW("menu navigation: cannot capture native scrolling-window draws");
        return;
    }
    LOGI("menu navigation: native window draw snapshots and list lifetimes tracked");
}

}  // namespace

void install() {
    u32 ev = elf::find("_ZN12LayoutButton7onEventERKN2im5EventE");
    fn_rect = elf::find("_ZN12LayoutButton13getActiveRectEv");
    if (!ev || !fn_rect || !cpu::hook_entry(ev, "LayoutButton::onEvent", on_button_event)) {
        LOGW("menu navigation: game functions not found");
        return;
    }
    // BenchGridButton inlines its base cleanup, so track it explicitly as well.
    // These destructors start with PC-relative loads. Hook just after their
    // prologues, while r0 is still this and before any fields are released.
    // Only the verified library/sites are supported; do not relocate a PC load.
    const struct {
        const char* symbol;
        u32 image_offset, hook_offset, first, second;
    } destructors[] = {
        {"_ZN12LayoutButtonD1Ev", 0xe11d4, 0x10, 0xe2843d05, 0xe48030a4},
        {"_ZN12LayoutButtonD2Ev", 0xe12fc, 0x10, 0xe2843d05, 0xe48030a4},
        {"_ZN15BenchGridButtonD1Ev", 0x93bb4, 0x0c, 0xe2833078, 0xe1a04000},
    };
    for (const auto& hook : destructors) {
        u32 method = elf::find(hook.symbol), site = method + hook.hook_offset;
        if (!method || method != mem::ELF_BASE + hook.image_offset || mem::r32(site) != hook.first ||
            mem::r32(site + 4) != hook.second || !cpu::hook_entry(site, hook.symbol, on_button_destroyed))
            LOGW("menu navigation: cannot track button destruction via %s", hook.symbol);
    }
    u32 wev = elf::find("_ZN15ScrollingWindow7onEventERKN2im5EventE");
    g_return_stub = cpu::register_hle("ScrollingWindow::onEvent return", on_window_return);
    if (wev) cpu::hook_entry(wev, "ScrollingWindow::onEvent", on_window_event);
    for (auto& w : g_wheel_windows) {
        const u32 window = elf::find(w.window_class), panel = elf::find(w.panel_class);
        if (window && panel) w.vtable = window + 8, w.panel_vtable = panel + 8;
    }
    const std::string draw = "4drawERN2im14SpriteGraphicsERN5eastl10shared_ptrINS0_11TexturePackENS3_9allocatorENS3_17smart_ptr_deleterIS5_EEEEffff";
    install_window_tracking(draw);
    if (u32 f = elf::find(("_ZN9StoreItem" + draw).c_str())) cpu::hook_entry(f, "StoreItem::draw", on_store_item_draw);
    if (u32 f = elf::find(("_ZN9BenchItem" + draw).c_str())) cpu::hook_entry(f, "BenchItem::draw", on_bench_item_draw);
}

void set_tap(std::function<void(float, float)> tap) { g_tap = std::move(tap); }
void set_quit(std::function<void()> ask_to_quit) { g_quit = std::move(ask_to_quit); }
bool click(float x, float y) {
    for (auto& b : usable())
        if (b.virt && MenuRect{float(b.x), float(b.y), float(b.w), float(b.h)}.contains(x, y)) {
            if (g_quit) g_quit();
            return true;
        }
    return false;
}

std::vector<Button> buttons() { return all_buttons(); }
std::vector<Button> usable_buttons() { return usable(); }
std::string focused() {
    if (!g_keyboard) return "";
    auto v = targets();
    const Button* b = find(v, g_focus);
    return b ? b->name : "";
}
void hide() { g_keyboard = false; }
void request_focus(std::vector<std::string> names) {
    if (g_keyboard) g_want_focus = std::move(names);
}

// Left / Right on Survival / Chapter Select: true if it was used to turn the page (or there is none that way),
// false to move the highlight as usual.
bool select_screen_step(const std::vector<Button>& v, const Button& cur, int dx) {
    if (!survival::select_screen_open()) return false;
    const auto is_card = [](const Button& b) { return b.name.rfind("BTN_CARD_", 0) == 0; };
    if (is_card(cur)) {
        const Button* n = step(v, cur, dx, 0, true);
        if (n && is_card(*n)) return false;
    } else if (cur.name.rfind("BTN_PAGE_", 0) != 0) {
        return false;  // the bottom bar
    }
    survival::select_page(dx, dx < 0);
    return true;
}

bool event(const SDL_Event& e, bool gameplay_active) {
    if (gameplay_active) {
        g_keyboard = false;
        return false;
    }
    // mouse in use: hide the highlight (small motions, e.g. the window gaining focus, do not count)
    if (e.type == SDL_MOUSEBUTTONDOWN || (e.type == SDL_MOUSEMOTION && std::abs(e.motion.xrel) + std::abs(e.motion.yrel) > 8)) {
        if (g_keyboard) LOGD("menu nav: highlight hidden (mouse)");
        g_keyboard = false;
        return false;
    }
    if (e.type == SDL_MOUSEWHEEL && e.wheel.y != 0) {
        if (!wheel_list(e.wheel.y) && !wheel_window(e.wheel.y)) return false;
        g_keyboard = false;  // mouse in use, and the highlighted entry may have scrolled away
        return true;
    }
    if (e.type != SDL_KEYDOWN) return false;
    int dx = 0, dy = 0, page_dir = 0;
    bool confirm = false;
    switch (e.key.keysym.scancode) {
    case SDL_SCANCODE_W: case SDL_SCANCODE_UP: dy = -1; break;
    case SDL_SCANCODE_S: case SDL_SCANCODE_DOWN: dy = 1; break;
    case SDL_SCANCODE_A: case SDL_SCANCODE_LEFT: dx = -1; break;
    case SDL_SCANCODE_D: case SDL_SCANCODE_RIGHT: dx = 1; break;
    case SDL_SCANCODE_PAGEUP: page_dir = -1; break;
    case SDL_SCANCODE_PAGEDOWN: page_dir = 1; break;
    case SDL_SCANCODE_SPACE: case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: confirm = true; break;
    default: return false;
    }
    if (input::capturing()) return true;  // Options waits for a controller binding: the highlight stays on that row
    if (page_dir != 0) {
        if (survival::select_screen_open()) {
            g_keyboard = true;
            survival::select_page(page_dir);
            return true;
        }
        if (!patches::options_open()) {
            if (g_repick > 0) return true;
            const auto v = targets();
            const Button* tab = store_tab(v, page_dir);
            if (!tab || !g_tap) {
                page_bench(page_dir);
                return true;
            }
            g_tap(tab->x + tab->w * 0.5f, tab->y + tab->h * 0.5f);
            g_keyboard = true;
            g_focus = 0;
            g_repick = 8;  // the tap takes four frames, and the new list is drawn after that
            g_pick_item = true;
            return true;
        }
        g_keyboard = true;
        if (patches::options_page(page_dir)) {
            g_focus = 0;
            g_repick = 1;
            g_repick_tries = 0;
        }
        return true;
    }
    auto v = targets();
    if (v.empty()) return false;
    if (patches::options_turning() || g_repick > 0) return true;  // page still turning
    const Button* cur = g_keyboard ? find(v, g_focus) : nullptr;
    if (!cur) {
        // first key, or the highlighted button went away: only show the highlight, so that a confirm never
        // presses a button the player has not seen highlighted
        const Button* first = patches::options_open() ? first_row(v) : nullptr;
        set_focus(first ? first : start_button(v));
        g_focus_auto = true;
        g_keyboard = true;
        return true;
    }
    g_focus_auto = false;
    if (cur->item && !confirm) {
        // along the list: the next entry, scrolled into view if need be
        const bool across = g_items[cur->obj].across;
        if (int dir = across ? dx : dy) {
            if (u32 to = next_item(cur->obj, dir)) {
                scroll_to_item(to);
                v = targets();
                set_focus(find(v, to));
                return true;
            }
        }
    }
    if (confirm) {
        if (e.key.repeat || !g_tap) return true;
        // (on an options row: its next value, or the row's action: wait for a key, reset)
        g_tap(cur->right_obj ? float(cur->right_x) : cur->x + cur->w * 0.5f, cur->y + cur->h * 0.5f);
        return true;
    }
    if (dx && select_screen_step(v, *cur, dx)) return true;
    if (dx && patches::options_open()) {
        const OptionsStep s = options_step(v, *cur, dx);
        if (s.move) set_focus(s.move);
        // a row that waits for a key or resets has no value to change: only confirm works it. A tap lasts
        // four frames, so a held direction must not start the next one sooner.
        if (s.adjust && g_tap && g_frame >= g_adjust_frame && !patches::options_row_is_action(cur->obj)) {
            g_adjust_frame = g_frame + 4;
            g_tap(float(dx < 0 ? cur->left_x : cur->right_x), cur->y + cur->h * 0.5f);
        }
        return true;
    }
    // left / right: stay in the row if possible, else move to the nearest button that way
    const Button* n = step(v, *cur, dx, dy, dx != 0);
    // up / down in a list of options rows: when the next row that way is not on screen, the page scrolls
    // one row and the highlight moves onto the row that comes into view
    if (dy && cur->in_window && patches::options_open() && (!n || !n->in_window)) {
        if (patches::options_wheel(-dy)) {
            const u32 obj = cur->obj;
            sync_window_scroll(obj);
            v = targets();
            cur = find(v, obj);
            const Button* m = cur ? step(v, *cur, 0, dy) : nullptr;
            if (m && m->in_window) set_focus(m);
            else if (!cur) {  // the highlighted row itself scrolled out: the row now in its place
                std::vector<Button> rows;
                for (auto& b : v)
                    if (b.in_window) rows.push_back(b);
                if (const Button* r = nearest(rows, g_fx, g_fy)) set_focus(find(v, r->obj));
            }
            return true;
        }
    }
    if (!n) n = step(v, *cur, dx, dy);
    if (n) set_focus(n);
    return true;
}

void frame(bool gameplay_active) {
    g_screen_w = g_config.screen_w;
    g_screen_h = g_config.screen_h;
    g_frame++;
    g_window_views.prune(g_frame);
    for (auto it = g_seen.begin(); it != g_seen.end();)
        it = it->second.frame + 2 < g_frame ? g_seen.erase(it) : std::next(it);
    g_windows.clear();  // (between game frames nothing is in progress)
    g_drawing_windows.clear();
    for (auto it = g_items.begin(); it != g_items.end();)
        it = it->second.frame + 2 < g_frame ? g_items.erase(it) : std::next(it);
    if (gameplay_active) g_focus = 0;  // the next menu starts afresh, not on the HUD's RIG icon
    if (gameplay_active || !g_keyboard) return;
    if (patches::options_turning()) return;
    if (g_repick > 0 && --g_repick > 0) return;
    auto v = targets();
    for (const auto& name : std::exchange(g_want_focus, {})) {
        const Button* want = find_name(v, name);
        if (!want) continue;
        set_focus(want);
        g_focus_auto = false;
        break;
    }
    const Button* b = find(v, g_focus);
    if (b && g_focus_auto && !patches::options_open()) {
        // buttons of a new screen can come up one after the other
        if (const Button* better = preferred_button(v); better && better != b) {
            set_focus(better);
            b = find(v, g_focus);
        }
    }
    if (!b) {
        if (v.empty()) return;
        // highlighted button gone (new screen / page): the screen's starting button; on an options page
        // its first row, waiting a little if the page's rows have not slid into view yet
        const bool pick_item = std::exchange(g_pick_item, false);
        const Button* first = patches::options_open() ? first_row(v) : pick_item ? first_item(v) : nullptr;
        if (!first && patches::options_open() && g_repick_tries++ < 45) {
            g_repick = 1;
            return;
        }
        set_focus(first ? first : start_button(v));
        g_focus_auto = !(first && first->item);
        b = find(v, g_focus);
    }
    // outline, pulsing
    float t = (SDL_GetTicks() % 1000) / 1000.0f, a = 0.6f + 0.4f * std::sin(t * 6.2832f);
    unsigned col = 0x40d0ff00u | unsigned(a * 255);
    float th = std::max(3.0f, g_screen_h / 240.0f), x = float(b->x), y = float(b->y), w = float(b->w), h = float(b->h);
    hle::overlay_rect(x - th, y - th, w + 2 * th, th, col);
    hle::overlay_rect(x - th, y + h, w + 2 * th, th, col);
    hle::overlay_rect(x - th, y, th, h, col);
    hle::overlay_rect(x + w, y, th, h, col);
}

}  // namespace menu_nav
