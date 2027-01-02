// Pure highlight rules for keyboard / controller menu navigation: where the highlight starts on a screen, and
// where a direction key takes it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace menu_nav {

struct Button {
    std::uint32_t obj = 0;
    std::string name;
    int x = 0, y = 0, w = 0, h = 0;  // game screen pixels
    bool item = false;               // an entry of the bench's or the store's list (not a LayoutButton)
    bool virt = false;      // drawn by a layout but no widget of the game's (the main menu's Quit): obj is not an address
    bool selected = false;  // the game shows it as the current choice (a difficulty, a profile, a card)
};

inline const Button* find(const std::vector<Button>& v, std::uint32_t obj) {
    for (auto& b : v)
        if (b.obj == obj) return &b;
    return nullptr;
}
inline const Button* find_name(const std::vector<Button>& v, std::string_view name) {
    for (auto& b : v)
        if (b.name == name) return &b;
    return nullptr;
}

// The button nearest (fx, fy), or the top-left one (of the game's own buttons: the first highlight on
// the main menu is Play, not the port's Quit button)
inline const Button* nearest(const std::vector<Button>& v, float fx, float fy) {
    const Button* best = nullptr;
    float bd = 1e30f;
    bool own = false;
    for (auto& b : v) own |= !b.virt;
    for (auto& b : v) {
        if (fx < 0 && own && b.virt) continue;
        float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f;
        float d = fx < 0 ? cy * 4 + cx : (cx - fx) * (cx - fx) + (cy - fy) * (cy - fy);
        if (d < bd) bd = d, best = &b;
    }
    return best;
}

// Next button from `from` in direction (dx, dy): must lie in that direction; prefers small
// sideways offset
inline const Button* step(const std::vector<Button>& v, const Button& from, int dx, int dy, bool same_row = false) {
    float fx = from.x + from.w * 0.5f, fy = from.y + from.h * 0.5f;
    const Button* best = nullptr;
    float bd = 1e30f;
    for (auto& b : v) {
        if (b.obj == from.obj) continue;
        if (same_row && (b.y >= from.y + from.h || b.y + b.h <= from.y)) continue;  // no vertical overlap
        float ox = b.x + b.w * 0.5f - fx, oy = b.y + b.h * 0.5f - fy;
        // sideways offset: how far apart the two are across the direction of travel (none when one is
        // above / beside the other, however wide they are: a list row under a tab)
        float gap = dy ? std::fabs(ox) - (b.w + from.w) * 0.5f : std::fabs(oy) - (b.h + from.h) * 0.5f;
        float along = ox * dx + oy * dy, side = std::max(0.0f, gap) + (std::fabs(ox * dy) + std::fabs(oy * dx)) * 0.02f;
        if (along <= 1) continue;
        float d = along + side * 2.5f;
        if (d < bd) bd = d, best = &b;
    }
    return best;
}

// The button the highlight should start on when the top-left one is a poor choice, or null: the choice that
// carries on (retry after dying, resume, replay) and otherwise whatever the game shows as selected.
inline const Button* preferred_button(const std::vector<Button>& v) {
    const auto has = [&](std::string_view name) { return find_name(v, name) != nullptr; };
    if (has("BTN_YES") && has("BTN_NO")) return find_name(v, "BTN_YES");  // "You are dead. Continue?"
    if (has("BTN_RESTART") && has("BTN_QUIT") && has("BTN_PLAY_PAUSE")) return find_name(v, "BTN_PLAY_PAUSE");
    if (has("BTN_REPLAY") && has("BTN_LEVELS")) return find_name(v, "BTN_REPLAY");
    for (auto& b : v)
        if (b.selected && !b.item) return &b;
    return nullptr;
}
inline const Button* start_button(const std::vector<Button>& v) {
    const Button* b = preferred_button(v);
    return b ? b : nearest(v, -1, -1);
}

// The Store's tab `dir` places to the right of the open one, or null if there is none that way or no Store is open.
inline const Button* store_tab(const std::vector<Button>& v, int dir) {
    std::vector<const Button*> tabs;
    for (auto& b : v)
        if (b.name == "BTN_SHOP" || b.name == "BTN_INVENTORY" || b.name == "BTN_DLC") tabs.push_back(&b);
    std::sort(tabs.begin(), tabs.end(), [](const Button* a, const Button* b) { return a->x < b->x; });
    for (int i = 0; i < int(tabs.size()); i++)
        if (tabs[i]->selected) return i + dir >= 0 && i + dir < int(tabs.size()) ? tabs[i + dir] : nullptr;
    return nullptr;
}

// The first entry in view of the Store's or the Bench's list, or null.
inline const Button* first_item(const std::vector<Button>& v) {
    const Button* best = nullptr;
    for (auto& b : v)
        if (b.item && (!best || b.y < best->y || (b.y == best->y && b.x < best->x))) best = &b;
    return best;
}

// An entry of a scrolling list: where it starts and how long it is, along the list
struct ListEntry {
    decltype(Button::obj) obj;
    float at, len;
};
// Mouse wheel over a list showing lo..hi: the nearest entry that is not fully in view towards the end
// (dir +1) or the start (-1); 0 when the list is already at that end.
inline decltype(Button::obj) wheel_target(const std::vector<ListEntry>& entries, float lo, float hi, int dir) {
    const float slack = 3.0f;  // as for "in view" elsewhere: the game draws entries slightly over the edge
    const ListEntry* best = nullptr;
    for (const auto& e : entries) {
        if (dir > 0 ? e.at + e.len < hi + slack : e.at > lo - slack) continue;
        if (!best || (dir > 0 ? e.at < best->at : e.at > best->at)) best = &e;
    }
    return best ? best->obj : 0;
}

// The next (dir +1) or previous (-1) page of a list showing lo..hi, as many entries as fit in view being one page. `scroll_to`
// is the entry to scroll into view for that and `first` the first one that is then shown; both are 0 at the end of the list.
// The last page is full too, so going back from there ends on the same pages as going forward.
struct ListPage {
    decltype(Button::obj) scroll_to = 0, first = 0;
};
inline ListPage list_page(std::vector<ListEntry> entries, float lo, float hi, int dir) {
    const float slack = 3.0f;
    std::sort(entries.begin(), entries.end(), [](const ListEntry& a, const ListEntry& b) { return a.at < b.at; });
    int shown = 0, first = -1;
    for (int i = 0; i < int(entries.size()); i++) {
        if (entries[i].at < lo - slack || entries[i].at + entries[i].len > hi + slack) continue;
        if (first < 0) first = i;
        shown++;
    }
    if (!shown) return {};
    const int last_first = int(entries.size()) - shown;  // where the last page starts
    const int to = std::clamp(dir > 0 ? (first / shown + 1) * shown : ((first + shown - 1) / shown - 1) * shown, 0, last_first);
    if (to == first) return {};
    return {entries[dir > 0 ? to + shown - 1 : to].obj, entries[to].obj};
}

}  // namespace menu_nav
