#include "story_info.h"

#include "cpu.h"
#include "elf_loader.h"
#include "game_patches.h"
#include "survival_mode_core.h"

namespace story {
namespace {

constexpr u32 kMinPtr = 0x10000u;
constexpr u32 kWorldObjective = 0xf4u, kObjectiveDefinition = 0x08u, kDefinitionTextId = 0x3cu;
constexpr u32 kGuestStringSize = 0x18u;

bool readable(u32 p, u32 size) { return p >= kMinPtr && mem::range_mapped(p, size); }

void append_utf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xc0 | (c >> 6));
        out += char(0x80 | (c & 0x3f));
    } else {
        out += char(0xe0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3f));
        out += char(0x80 | (c & 0x3f));
    }
}

// An eastl::basic_string<wchar_t> of the game (UTF-16, begin and end pointers).
std::string read_wstring(u32 at) {
    std::string out;
    if (!readable(at, 8)) return out;
    const u32 begin = mem::r32(at), end = mem::r32(at + 4);
    if (end <= begin || end - begin > 2048 || !readable(begin, end - begin)) return out;
    for (u32 p = begin; p + 1 < end; p += 2) {
        const char32_t c = mem::r16(p);
        if (!c) break;
        append_utf8(out, c == U'\n' ? U' ' : c);
    }
    return out;
}

// The game's text for an ID, in its language. Asked once per ID: the lookup allocates in the game.
const std::string& game_text(const std::string& id) {
    static std::string last_id, last_text;
    if (id == last_id) return last_text;
    last_id = id;
    last_text.clear();
    static const u32 fn_instance = elf::find("_ZN2im11TextManager11getInstanceEv");
    static const u32 fn_get = elf::find("_ZN2im11TextManager9getStringEPKc");
    static const u32 fn_free = elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE14DeallocateSelfEv");
    if (id.empty() || id.size() > 127 || !fn_instance || !fn_get || !fn_free) return last_text;
    static const u32 id_buffer = mem::data_alloc(128, 4), result = mem::data_alloc(kGuestStringSize, 4);
    for (std::size_t i = 0; i <= id.size(); ++i) mem::w8(id_buffer + u32(i), i < id.size() ? u8(id[i]) : u8(0));
    for (u32 i = 0; i < kGuestStringSize; i += 4) mem::w32(result + i, 0);
    const u32 manager = cpu::call(fn_instance, {});
    if (manager < kMinPtr) return last_text;
    cpu::call(fn_get, {result, manager, id_buffer});
    last_text = read_wstring(result);
    cpu::call(fn_free, {result});
    return last_text;
}

}  // namespace

std::string objective(u32 world) {
    if (!readable(world, kWorldObjective + 4)) return {};
    const u32 current = mem::r32(world + kWorldObjective);
    if (!readable(current, kObjectiveDefinition + 4)) return {};
    const u32 definition = mem::r32(current + kObjectiveDefinition);
    return readable(definition, kDefinitionTextId + 8) ? game_text(read_wstring(definition + kDefinitionTextId)) : "";
}

Chapter chapter() {
    const std::string level = patches::current_level();
    const int number = survival_core::unlocked_chapter_count(level, false);
    if (level.empty() || number < 1 || number > int(survival_core::kChapters.size())) return {};
    return {"Chapter " + std::to_string(number), survival_core::kChapters[std::size_t(number - 1)].title};
}

}  // namespace story
