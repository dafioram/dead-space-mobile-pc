// Synthetic SBIN schemas/layouts only. No game assets, saves or extracted bytes.
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "rig_story.h"
#include "sbin.h"

namespace {
using Bytes = std::vector<uint8_t>;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template <class T> void append(Bytes& bytes, T value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), p, p + sizeof value);
}
template <class T> void put(Bytes& bytes, size_t offset, T value) { std::memcpy(bytes.data() + offset, &value, sizeof value); }
template <class T> T get(const uint8_t* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}
void chunk(Bytes& file, const char* tag, const Bytes& body) {
    file.insert(file.end(), tag, tag + 4);
    append(file, uint32_t(body.size()));
    append(file, uint32_t(0));  // the parser does not require source chunk hashes
    file.insert(file.end(), body.begin(), body.end());
    while (file.size() % 4) file.push_back(0);
}

enum Struct : uint16_t { kLayout, kEntity, kVertex, kFont, kDescription };

sbin::Database schema() {
    std::vector<std::string> strings;
    auto intern = [&](const std::string& s) {
        strings.push_back(s);
        return uint16_t(strings.size());
    };
    struct Field { const char* name; uint16_t type, offset; };
    Bytes structures, fields;
    uint16_t field_count = 0;
    auto structure = [&](const char* name, std::initializer_list<Field> members) {
        append(structures, intern(name));
        append(structures, field_count);
        append(structures, uint16_t(members.size()));
        for (const auto& f : members) {
            append(fields, intern(f.name));
            append(fields, f.type);
            append(fields, f.offset);
            append(fields, uint16_t(0));
            ++field_count;
        }
    };
    structure("Layout", {{"layoutId", 13, 0}, {"entities", 17, 4}});
    structure("Entity", {{"entityName", 13, 0}, {"type", 13, 2}, {"font", 13, 4}, {"align", 13, 6}, {"colorId", 13, 8},
                         {"caseTransformOverride", 13, 10}, {"vertices", 17, 12}, {"isVisible", 9, 16}});
    structure("Vertex", {{"x", 10, 0}, {"y", 10, 4}, {"anchorx", 10, 8}, {"anchory", 10, 12}});
    structure("Font", {{"fileName", 13, 0}, {"size", 10, 4}});
    structure("FontDescription", {{"descriptionId", 13, 0}, {"fontIndex", 5, 4}, {"fallbackFontIndex", 5, 8}});
    Bytes strs;
    append(strs, uint32_t(strings.size()));
    for (const auto& s : strings) {
        append(strs, uint32_t(s.size()));
        strs.insert(strs.end(), s.begin(), s.end());
    }
    Bytes headers, data;
    append(headers, uint32_t(2));  // an empty synthetic root array
    append(data, uint16_t(5));
    append(data, uint16_t(0));
    append(data, uint32_t(0));
    Bytes file{'S', 'B', 'I', 'N'};
    append(file, uint32_t(2));
    chunk(file, "STRU", structures);
    chunk(file, "FIEL", fields);
    chunk(file, "STRS", strs);
    chunk(file, "OHDR", headers);
    chunk(file, "DATA", data);
    sbin::Database db;
    require(db.parse(file), "synthetic schema must parse");
    return db;
}

struct Fixture {
    sbin::Database db = schema();
    size_t panel = 0, rig = 0, fonts = 0, descriptions = 0;

    explicit Fixture(bool with_text = true, bool with_font = true, int32_t font_index = 1, bool with_rig = true) {
        Bytes list;
        for (const float size : {14.0f, 12.0f}) {
            Bytes font(8);
            put(font, 0, db.add_string("Synthetic.ttf"));
            put(font, 4, size);
            append(list, int32_t(db.add_struct_object(kFont, font)));
        }
        fonts = db.add_array(15, 0, 2, list);
        list.clear();
        const auto describe = [&](const char* name, int32_t index) {
            Bytes description(12);
            put(description, 0, db.add_string(name));
            put(description, 4, index);
            put(description, 8, int32_t(0));
            append(list, int32_t(db.add_struct_object(kDescription, description)));
        };
        describe("FONT_LARGE_WHITE", 0);
        describe(with_font ? "FONT_NORMAL_WHITE" : "FONT_OTHER", font_index);
        descriptions = db.add_array(15, 0, 2, list);

        Bytes entities;
        const auto entity = [&](const char* name, const char* type) {
            Bytes e(size_t(db.struct_size(kEntity)));
            put(e, 0, db.add_string(name));
            put(e, 2, db.add_string(type));
            put(e, 4, db.add_string("FONT_NORMAL_WHITE"));
            put(e, 12, int32_t(db.add_array(16, kVertex, 1, Bytes(16))));
            e[16] = 1;
            entities.insert(entities.end(), e.begin(), e.end());
        };
        entity("ICON NODE", "IMAGE");
        if (with_text) entity("NODE_AMMOUNT", "MUTABLETEXT");
        panel = db.add_array(16, kEntity, with_text ? 2 : 1, entities);
        Bytes layout(8);
        put(layout, 0, db.add_string("HUD_RIG_NODES"));
        put(layout, 4, int32_t(panel));
        db.add_struct_object(kLayout, layout);
        if (!with_rig) return;
        entities.clear();
        entity("BTN_LIST_SEP1", "IMAGE");
        rig = db.add_array(16, kEntity, 1, entities);
        put(layout, 0, db.add_string("HUD_RIG"));
        put(layout, 4, int32_t(rig));
        db.add_struct_object(kLayout, layout);
    }

    struct Text {
        bool found = false;
        std::string type, font, align, color;
        float left = 0, top = 0, right = 0, bottom = 0;  // on the screen
    };
    Text text(const char* name, float screen_width) { return find(panel, name, screen_width - 75, 320 - 48); }
    Text start_menu_text(const char* name) { return find(rig, name, 0, 0); }
    // x, y: where the owner of the list is on the screen
    Text find(size_t list, const char* name, float x, float y) {
        const uint32_t stride = db.array_stride(list);
        for (uint32_t i = 0; i < db.array_count(list); ++i) {
            const uint8_t* e = db.body(list) + size_t(i) * stride;
            if (db.string(get<uint16_t>(e)) != name) continue;
            const auto corners = size_t(get<int32_t>(e + 12));
            require(db.array_count(corners) == 2 && e[16] == 1, "a visible text with two corners");
            const uint8_t* v = db.body(corners);
            return {true, db.string(get<uint16_t>(e + 2)), db.string(get<uint16_t>(e + 4)), db.string(get<uint16_t>(e + 6)), db.string(get<uint16_t>(e + 8)),
                    get<float>(v) + x, get<float>(v + 4) + y, get<float>(v + 16) + x, get<float>(v + 20) + y};
        }
        return {};
    }
};

void test_places() {
    for (const float width : {426.7f, 512.0f, 568.9f, 764.4f}) {  // 4:3, 16:10, 16:9, 21:9
        Fixture f;
        require(rig_story::patch_layout(f.db, width), "supported layout must be patched");
        const auto number = f.text("PORT_CHAPTER_NUMBER", width), title = f.text("PORT_CHAPTER_TITLE", width),
                   objective = f.text("PORT_OBJECTIVE", width);
        for (const auto& text : {number, title, objective}) {
            require(text.found && text.type == "MUTABLEWRAPTEXT" && text.align == "LEFT|TOP", "a text that wraps");
            require(text.left >= 70 && std::fabs(text.right - (width - 214)) < 0.01f, "between the pause button and the weapons");
            require(text.top >= 12 && text.bottom <= 80, "at the top");
        }
        const bool wide = width > 500;
        require(wide ? title.top == number.top && title.left > number.left + 48 : title.top >= number.bottom && title.left == number.left,
                "the title follows the number, or goes below it on narrow screens");
        require(objective.top >= title.bottom, "the objective is below both");
    }
}

void test_start_menu() {
    for (const float width : {426.7f, 568.9f}) {
        Fixture f;
        require(rig_story::patch_layout(f.db, width), "supported layout must be patched");
        for (const char* name : {"CHAPTER_NUMBER", "CHAPTER_TITLE", "OBJECTIVE"}) {
            const auto rig = f.text((std::string("PORT_") + name).c_str(), width),
                       start = f.start_menu_text((std::string("PORT_START_") + name).c_str());
            const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
            require(rig.found && start.found && start.type == rig.type && start.font == rig.font && start.align == rig.align &&
                        start.color == rig.color, "the same text in the start menu");
            require(near(start.left, rig.left) && near(start.top, rig.top) && near(start.right, rig.right) && near(start.bottom, rig.bottom),
                    "at the same place on the screen");
        }
    }
}

void test_font() {
    Fixture f;
    require(rig_story::patch_layout(f.db, 569), "supported layout must be patched");
    require(f.db.array_count(f.fonts) == 3 && f.db.array_count(f.descriptions) == 3, "one font and its description are added");
    const auto object = [&](size_t list, size_t i) { return f.db.body(size_t(get<int32_t>(f.db.body(list) + 4 * i))); };
    require(get<float>(object(f.fonts, 0) + 4) == 14 && get<float>(object(f.fonts, 1) + 4) == 12, "the game's own stay as they are");
    require(get<float>(object(f.fonts, 2) + 4) == 10 && f.db.string(get<uint16_t>(object(f.fonts, 2))) == "Synthetic.ttf",
            "the new one is the same font, smaller");
    require(get<int32_t>(object(f.descriptions, 2) + 4) == 2 && get<int32_t>(object(f.descriptions, 1) + 4) == 1, "each points to its own");
    require(f.db.string(get<uint16_t>(object(f.descriptions, 2))) == f.text("PORT_OBJECTIVE", 569).font, "and the texts use it");
}

void test_repeated_and_unsupported() {
    Fixture f;
    require(rig_story::patch_layout(f.db, 569) && rig_story::patch_layout(f.db, 569), "patching twice is harmless");
    require(f.db.array_count(f.panel) == 5 && f.db.array_count(f.rig) == 4 && f.db.array_count(f.fonts) == 3, "and adds nothing");
    Fixture reloaded;
    require(rig_story::patch_layout(reloaded.db, 569), "supported layout must be patched");
    sbin::Database again;
    require(again.parse(reloaded.db.serialize()), "the patched file must be readable");

    Fixture no_text(false), no_font(true, false), bad_font(true, true, 7), narrow, no_rig(true, true, 1, false);
    require(!rig_story::patch_layout(no_text.db, 569) && no_text.db.array_count(no_text.panel) == 1, "no template");
    require(!rig_story::patch_layout(no_font.db, 569) && no_font.db.array_count(no_font.panel) == 2, "no font to copy");
    require(!rig_story::patch_layout(bad_font.db, 569) && bad_font.db.array_count(bad_font.fonts) == 2, "a font that does not exist");
    require(!rig_story::patch_layout(narrow.db, 300) && narrow.db.array_count(narrow.panel) == 2, "no room for it");
    require(!rig_story::patch_layout(no_rig.db, 569) && no_rig.db.array_count(no_rig.panel) == 2, "no start menu");
}

}  // namespace

int main() {
    try {
        test_places();
        test_start_menu();
        test_font();
        test_repeated_and_unsupported();
        std::cout << "RIG story tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "RIG story tests failed: " << e.what() << "\n";
        return 1;
    }
}
