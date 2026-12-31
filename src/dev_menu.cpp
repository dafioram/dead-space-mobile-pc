#include "dev_menu.h"

#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "input.h"
#include "log.h"
#include "memory.h"

namespace dev_menu {
namespace {

// Application (im::M3GApplication), as Application::startModelViewer (0x208520) uses it
constexpr u32 kMenuLayer = 0x44;  // im::debug::DebugMenuLayer*
constexpr u32 kScreen = 0xc0;     // im::Layer* of the main menu, the viewer, ...
constexpr u32 kVisible = 0x3c;    // DebugMenuLayer: drawn and given events (DebugMenuLayer::onDraw, onEvent)

u32 g_app = 0;          // the Application, once it has built the menu (asking the game for it any earlier crashes)
bool g_viewer = false;  // the viewer was started, and no level since

// The object in a pointer field of Application, if it is of the class with this vtable
u32 member(u32 field, u32 table) {
    if (!g_app || !table || !mem::range_mapped(g_app + field, 4)) return 0;
    const u32 object = mem::r32(g_app + field);
    return object && mem::range_mapped(object, 0x40) && mem::r32(object) == table + 8 ? object : 0;
}
u32 menu_layer() {
    static u32 table = elf::find("_ZTVN2im5debug14DebugMenuLayerE");
    return member(kMenuLayer, table);
}

// The viewer's entries in the menu ask the viewer itself what they show, and the game leaves them there when it is gone:
// the next look at the menu, as when a level loads, then reads freed memory and crashes.
void on_viewer_destroyed(cpu::Ctx&) {
    static u32 list = elf::find("_ZN2im5debug10ActionList13getActionListEv"),
               remove = elf::find("_ZN2im5debug10ActionList6removeERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    static const u32 names[] = {guest::wstring("Viewer/Models"), guest::wstring("Viewer/Textures"), guest::wstring("Viewer/Particles")};
    if (!list || !remove) return;
    for (u32 name : names) cpu::call(remove, {cpu::call(list, {}), name});
    g_viewer = false;
}

bool leave_viewer() {
    static u32 fn = elf::find("_ZN11Application21startMainMenuNoSplashEv");
    if (!fn) return false;
    cpu::call(fn, {g_app});  // (closes the menu too)
    g_viewer = false;
    return true;
}

// The shapes that walls and floors are felt by have no texture: in the viewer they are white and cover the rest.
void hide_collision(cpu::Ctx& c) {
    static u32 collect = elf::find("_ZN5Model22collectNodesWithPrefixERN5eastl6vectorIN4midp23ReferenceCountedPointerIN3m3g4NodeEEENS0_9allocatorEEERS5_RKNS0_12basic_stringIwN2im20StringEASTLAllocatorEEE"),
               show = elf::find("_ZN3m3g4Node18setRenderingEnableEa"), release = elf::find("_ZN4midp6DECREFEPKNS_16ReferenceCountedE"),
               free = elf::find("_ZdaPv");
    static const u32 prefix = guest::wstring("collision"), nodes = mem::heap_alloc(32, 8);
    const u32 model = mem::r32(c.reg(4) + 0x1b4), group = model ? mem::r32(model + 8) : 0;
    if (!collect || !show || !release || !free || !group) return;
    for (u32 i = 0; i < 32; i += 4) mem::w32(nodes + i, 0);  // an empty vector
    cpu::call(collect, {nodes, group, prefix});
    const u32 begin = mem::r32(nodes), end = mem::r32(nodes + 4);
    LOGD("dev menu: %u collision shapes hidden", (end - begin) / 4);
    for (u32 p = begin; p < end; p += 4) {
        cpu::call(show, {mem::r32(p), 0});
        cpu::call(release, {mem::r32(p)});
    }
    if (begin) cpu::call(free, {begin});
}

// LayerModelViewer::displayModel shows only one piece of an environment file (env_*), a power cable, and crashes on a file
// without one: the tram tunnel and others. Its test for "env_" is turned off, so that these files are shown whole.
void show_whole_environments() {
    constexpr u32 kBranch = 0xbe668, kFixed = 0xea00001a;  // B +be6d8
    const struct {
        u32 offset, expected;
    } guards[] = {{0xbe664, 0xe3700001}, {kBranch, 0x0a00001a}, {0xbe6d8, 0xe59431b4}};  // CMN r0,#1; BEQ; LDR r3,[r4,#0x1b4]
    for (const auto& g : guards)
        if (!mem::range_mapped(mem::ELF_BASE + g.offset, 4) || mem::r32(mem::ELF_BASE + g.offset) != g.expected)
            return LOGW("dev menu: unsupported instruction at +%x; environment models may crash the viewer", g.offset);
    mem::w32(mem::ELF_BASE + kBranch, kFixed);
    cpu::hook_entry(mem::ELF_BASE + 0xbe6d8, "LayerModelViewer::displayModel, model loaded", hide_collision);
}

}  // namespace

void install() {
    show_whole_environments();
    if (u32 f = elf::find("_ZN11Application19initializeDebugMenuEv"))
        cpu::hook_entry(f, "Application::initializeDebugMenu", [](cpu::Ctx& c) { g_app = c.reg(0); });
    if (u32 f = elf::find("_ZN11Application16startModelViewerEv"))  // also from the menu: Viewer > Start
        cpu::hook_entry(f, "Application::startModelViewer", [](cpu::Ctx&) { g_viewer = true; });
    if (u32 f = elf::find("_ZN16LayerModelViewerD1Ev"))
        cpu::hook_entry(f, "LayerModelViewer::~LayerModelViewer", on_viewer_destroyed);
    if (u32 f = elf::find("_ZN11Application9loadLevelERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEi"))
        cpu::hook_entry(f, "Application::loadLevel (viewer)", [](cpu::Ctx&) { g_viewer = false; });
}

bool is_open() {
    const u32 layer = menu_layer();
    return layer && mem::r8(layer + kVisible) != 0;
}

bool set_open(bool open) {
    static u32 fn = elf::find("_ZN2im5debug14DebugMenuLayer10setVisibleEa");
    const u32 layer = menu_layer();
    if (!fn || !layer) return false;
    if (open) input::release_all();  // keys held now must not stay down
    cpu::call(fn, {layer, open ? 1u : 0u});
    return true;
}

bool start_viewer() {
    static u32 fn = elf::find("_ZN11Application16startModelViewerEv");
    // The viewer puts its lists into the menu and crashes if that has never been opened.
    if (!fn || !set_open(true)) return false;
    LOGI("dev menu: starting the viewer");
    cpu::call(fn, {g_app});  // (closes the menu)
    return set_open(true);
}

bool viewer_open() {
    static u32 table = elf::find("_ZTV16LayerModelViewer");
    return g_viewer && member(kScreen, table) != 0;
}

bool event(const SDL_Event& e) {
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode key = e.key.keysym.scancode;
        if (key == SDL_SCANCODE_ESCAPE && !e.key.repeat) {
            if (is_open()) set_open(false);
            else leave_viewer();
            return true;
        }
        // F8, F11, F12 and Alt+Enter work as always; no other key reaches the game or its menus
        return !(key >= SDL_SCANCODE_F1 && key <= SDL_SCANCODE_F12) &&
               !(key == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT));
    }
    case SDL_CONTROLLERBUTTONDOWN:
        if (e.cbutton.button == SDL_CONTROLLER_BUTTON_B) {
            if (is_open()) set_open(false);
            else leave_viewer();
        }
        return true;
    default: return false;
    }
}

}  // namespace dev_menu
