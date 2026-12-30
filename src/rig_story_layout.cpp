#include "rig_story.h"

#include <cstring>
#include <iterator>
#include <vector>

#include "sbin.h"

namespace rig_story {
namespace {

using Bytes = std::vector<uint8_t>;

template <class T> T read(const uint8_t* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}
template <class T> void write(uint8_t* p, T value) { std::memcpy(p, &value, sizeof value); }

constexpr const char* kFont = "FONT_PORT_SMALL";
constexpr float kFontSize = 10.0f;  // the game's own small text is 12, too wide for the longest objectives
constexpr float kLineHeight = 12.0f;
// The game draws the parts of the RIG one by one, so text has to be inside one of them. The panel with the Power
// Nodes is never clipped. This is its place, from the right and bottom edges of the screen.
constexpr float kPanelRight = 75.0f, kPanelBottom = 48.0f, kScreenHeight = 320.0f;
// The start menu hides that panel. Its lines between the buttons are drawn from the RIG itself, and so are its texts.
// From the pause button to the weapons, which start this far from the right edge of the screen.
constexpr float kLeft = 72.0f, kRight = 214.0f;
constexpr float kNumberWidth = 53.0f;     // "Chapter 12"
constexpr float kOneLineWidth = 165.0f;  // with the longest title after it

constexpr uint16_t kObjectReference = 15, kInlineStruct = 16;  // element types of arrays

Bytes contents(sbin::Database& db, size_t array) {
    const uint8_t* p = db.body(array);
    return {p, p + size_t(db.array_count(array)) * db.array_stride(array)};
}

// The array that lists the objects of a structure; -1 if there is none.
int find_list(sbin::Database& db, int structure) {
    for (size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) != 2 || db.array_elem_type(i) != kObjectReference || !db.array_count(i)) continue;
        const Bytes list = contents(db, i);
        bool all = true;
        for (size_t at = 0; at < list.size() && all; at += 4) {
            const auto object = read<int32_t>(&list[at]);
            all = object >= 0 && size_t(object) < db.object_count() && db.kind(size_t(object)) == 0 && db.struct_of(size_t(object)) == structure;
        }
        if (all) return int(i);
    }
    return -1;
}

void append_to_list(sbin::Database& db, size_t array, size_t object) {
    Bytes list = contents(db, array);
    const auto count = uint32_t(list.size() / 4);
    list.resize(list.size() + 4);
    write<int32_t>(&list[size_t(count) * 4], int32_t(object));
    db.add_array(kObjectReference, db.array_struct(array), count + 1, list);
    db.replace_with_last(array);
}

// The game's small font once more, in a smaller size.
bool add_font(sbin::Database& db) {
    const int font = db.find_struct("Font"), description = db.find_struct("FontDescription");
    if (font < 0 || description < 0) return false;
    const int size = db.field_offset(font, "size"), id = db.field_offset(description, "descriptionId"),
              index = db.field_offset(description, "fontIndex");
    const int fonts = find_list(db, font), descriptions = find_list(db, description);
    const uint16_t normal = db.find_string("FONT_NORMAL_WHITE");
    if (size < 0 || id < 0 || index < 0 || fonts < 0 || descriptions < 0 || !normal) return false;
    const Bytes all_fonts = contents(db, size_t(fonts)), all = contents(db, size_t(descriptions));
    const auto copy = [&](int32_t object, int structure) {
        const uint8_t* p = db.body(size_t(object));
        return Bytes(p, p + db.struct_size(structure));
    };
    for (size_t at = 0; at < all.size(); at += 4) {
        Bytes added = copy(read<int32_t>(&all[at]), description);
        if (read<uint16_t>(&added[size_t(id)]) != normal) continue;
        const int32_t source = read<int32_t>(&added[size_t(index)]);
        if (source < 0 || size_t(source) * 4 >= all_fonts.size()) return false;
        Bytes smaller = copy(read<int32_t>(&all_fonts[size_t(source) * 4]), font);
        write<float>(&smaller[size_t(size)], kFontSize);
        write<int32_t>(&added[size_t(index)], int32_t(all_fonts.size() / 4));
        write<uint16_t>(&added[size_t(id)], db.add_string(kFont));
        append_to_list(db, size_t(fonts), db.add_struct_object(uint16_t(font), smaller));
        append_to_list(db, size_t(descriptions), db.add_struct_object(uint16_t(description), added));
        return true;
    }
    return false;
}

int32_t entities_of(sbin::Database& db, const char* layout_id) {
    const int layout = db.find_struct("Layout"), entity = db.find_struct("Entity");
    const int id = db.field_offset(layout, "layoutId"), entities = db.field_offset(layout, "entities");
    const uint16_t wanted = db.find_string(layout_id);
    if (id < 0 || entities < 0 || !wanted) return -1;
    for (size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) != 0 || db.struct_of(i) != layout || read<uint16_t>(db.body(i) + id) != wanted) continue;
        const int32_t array = read<int32_t>(db.body(i) + entities);
        const bool usable = array >= 0 && size_t(array) < db.object_count() && db.kind(size_t(array)) == 2 &&
                            db.array_elem_type(size_t(array)) == kInlineStruct && db.array_struct(size_t(array)) == entity &&
                            db.array_count(size_t(array)) && db.array_stride(size_t(array)) == uint32_t(db.struct_size(entity));
        return usable ? array : -1;
    }
    return -1;
}

}  // namespace

bool patch_layout(sbin::Database& db, float screen_width) {
    const int entity = db.find_struct("Entity"), vertex = db.find_struct("Vertex");
    if (db.find_struct("Layout") < 0 || entity < 0 || vertex < 0) return false;
    const auto field = [&](const char* name) { return db.field_offset(entity, name); };
    const int name = field("entityName"), type = field("type"), font = field("font"), align = field("align"),
              color = field("colorId"), letters = field("caseTransformOverride"), vertices = field("vertices");
    const int x = db.field_offset(vertex, "x"), y = db.field_offset(vertex, "y");  // the anchors stay 0: top left
    for (const int offset : {name, type, font, align, color, letters, vertices, x, y}) {
        if (offset < 0) return false;
    }
    const float width = screen_width - kLeft - kRight;
    const int32_t panel = entities_of(db, "HUD_RIG_NODES"), rig = entities_of(db, "HUD_RIG");
    if (panel < 0 || rig < 0 || width < 100.0f) return false;

    const uint32_t stride = db.array_stride(size_t(panel)), count = db.array_count(size_t(panel));
    Bytes all = contents(db, size_t(panel)), text;
    for (size_t at = 0; at < all.size(); at += stride) {
        if (db.string(read<uint16_t>(&all[at + size_t(name)])) == "PORT_CHAPTER_NUMBER") return true;  // already patched
        if (text.empty() && db.string(read<uint16_t>(&all[at + size_t(type)])) == "MUTABLETEXT") {
            text.assign(all.begin() + std::ptrdiff_t(at), all.begin() + std::ptrdiff_t(at + stride));
        }
    }
    if (text.empty() || !add_font(db)) return false;

    const bool one_line = width >= kOneLineWidth;
    const float top = one_line ? 22.0f : 12.0f, title_top = one_line ? top : top + kLineHeight;
    struct Line {
        const char *name, *start_menu_name, *color;
        float left, top, lines;
    };
    const Line lines[] = {{"PORT_CHAPTER_NUMBER", "PORT_START_CHAPTER_NUMBER", "UI_HEADER_TOP", kLeft, top, 1},
                          {"PORT_CHAPTER_TITLE", "PORT_START_CHAPTER_TITLE", "DEFAULT_WHITE", one_line ? kLeft + kNumberWidth : kLeft, title_top, 1},
                          {"PORT_OBJECTIVE", "PORT_START_OBJECTIVE", "DEFAULT_WHITE", kLeft, title_top + kLineHeight + 2, 3}};
    // `origin` is where the place of the list's owner starts on the screen.
    const auto add_line = [&](Bytes& list, const Line& line, const char* line_name, float origin_x, float origin_y) {
        Bytes corners(size_t(db.struct_size(vertex)) * 2);
        uint8_t *a = corners.data(), *b = a + db.struct_size(vertex);
        write<float>(a + x, line.left - origin_x), write<float>(a + y, line.top - origin_y);
        write<float>(b + x, screen_width - kRight - origin_x), write<float>(b + y, line.top + line.lines * kLineHeight - origin_y);
        Bytes e = text;
        write<uint16_t>(&e[size_t(name)], db.add_string(line_name));
        write<uint16_t>(&e[size_t(type)], db.add_string("MUTABLEWRAPTEXT"));
        write<uint16_t>(&e[size_t(font)], db.add_string(kFont));
        write<uint16_t>(&e[size_t(align)], db.add_string("LEFT|TOP"));
        write<uint16_t>(&e[size_t(color)], db.add_string(line.color));
        write<uint16_t>(&e[size_t(letters)], db.add_string("MIXEDCASE"));
        write<int32_t>(&e[size_t(vertices)], int32_t(db.add_array(kInlineStruct, uint16_t(vertex), 2, corners)));
        list.insert(list.end(), e.begin(), e.end());
    };
    const uint32_t rig_count = db.array_count(size_t(rig));
    Bytes rig_all = contents(db, size_t(rig));
    for (const Line& line : lines) {
        add_line(all, line, line.name, screen_width - kPanelRight, kScreenHeight - kPanelBottom);
        add_line(rig_all, line, line.start_menu_name, 0, 0);
    }
    db.add_array(kInlineStruct, uint16_t(entity), count + uint32_t(std::size(lines)), all);
    db.replace_with_last(size_t(panel));
    db.add_array(kInlineStruct, uint16_t(entity), rig_count + uint32_t(std::size(lines)), rig_all);
    db.replace_with_last(size_t(rig));
    return true;
}

}  // namespace rig_story
