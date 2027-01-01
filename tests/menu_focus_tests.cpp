#include "menu_focus.h"

#include <iostream>
#include <stdexcept>

namespace {

using menu_nav::Button;
using Buttons = std::vector<Button>;

void require(bool okay, const char* why) {
    if (!okay) throw std::runtime_error(why);
}

Button at(std::uint32_t obj, const char* name, int x, int y, int w = 100, int h = 60) {
    Button b;
    b.obj = obj;
    b.name = name;
    b.x = x, b.y = y, b.w = w, b.h = h;
    return b;
}
Button selected(Button b) {
    b.selected = true;
    return b;
}
std::string start_of(const Buttons& v) {
    const Button* b = menu_nav::start_button(v);
    return b ? b->name : "";
}

void test_starting_highlight() {
    require(start_of({}).empty(), "an empty screen has no starting button");
    require(start_of({at(1, "BTN_NO", 67, 609), at(2, "BTN_YES", 1077, 609)}) == "BTN_YES",
            "the death dialog starts on Yes (retry), not on the leftmost No");
    require(start_of({at(1, "BTN_NO", 67, 609), at(2, "BTN_OK", 1077, 609)}) == "BTN_NO",
            "quit and delete confirmations keep starting on No");
    require(start_of({at(1, "BTN_RIG", 1130, 20), at(2, "BTN_PLAY_PAUSE", 20, 20), at(3, "BTN_RESTART", 10, 170),
                      at(4, "BTN_OPTIONS", 10, 270), at(5, "BTN_QUIT", 10, 470)}) == "BTN_PLAY_PAUSE",
            "the pause menu starts on Resume");
    require(start_of({at(1, "BTN_LEVELS", 20, 600), at(2, "BTN_HOME", 600, 600), at(3, "BTN_REPLAY", 1100, 600)}) ==
                "BTN_REPLAY",
            "Survival Results start on Replay");
    require(start_of({at(1, "BTN_PLAY", 20, 640), at(2, "BTN_OPTIONS", 270, 640)}) == "BTN_PLAY",
            "a screen without a rule starts on its top-left button");
}

void test_difficulty_follows_selection() {
    const auto screen = [](int chosen) {
        Buttons v;
        const char* names[] = {"BTN_NIGHTMARE", "BTN_HARD", "BTN_NORMAL", "BTN_EASY"};
        for (int i = 0; i < 4; i++) {
            v.push_back(at(std::uint32_t(i + 1), names[i], 130, 160 + 95 * i, 800, 70));
            v.back().selected = i == chosen;
        }
        v.push_back(at(9, "BTN_OK", 1077, 609));
        return v;
    };
    require(start_of(screen(2)) == "BTN_NORMAL", "a new game starts on the selected Normal, not on Nightmare");
    require(start_of(screen(1)) == "BTN_HARD", "New Game+ starts on the difficulty it was last played on");
    require(start_of(screen(0)) == "BTN_NIGHTMARE", "Nightmare is the start only when it is selected");
    require(start_of(screen(3)) == "BTN_EASY", "Easy is found below the others");
    Buttons list{at(1, "BENCH_ITEM", 100, 100), selected(at(2, "BENCH_ITEM", 300, 100))};
    list[0].item = list[1].item = true;
    require(menu_nav::preferred_button(list) == nullptr, "list entries select themselves as the highlight reaches them");
}

// Bench: six pictures 103 wide, three in view from 44 to 353
void test_wheel_target() {
    auto bench = [](float scroll) {
        std::vector<menu_nav::ListEntry> v;
        for (unsigned i = 0; i < 6; i++) v.push_back({i + 1, 44 + 103.0f * i + scroll, 103});
        return v;
    };
    const auto target = [&](float scroll, int dir) { return menu_nav::wheel_target(bench(scroll), 44, 353, dir); };
    require(target(0, 1) == 4, "wheel down brings the next entry into view");
    require(target(0, -1) == 0, "wheel up does nothing at the start");
    require(target(-309, 1) == 0, "wheel down does nothing at the end");
    require(target(-309, -1) == 3, "wheel up brings the previous entry into view");
    require(target(-50, 1) == 4 && target(-50, -1) == 1, "after a drag, the entry that is cut off comes first");
    require(menu_nav::wheel_target({}, 44, 353, 1) == 0, "an empty list has nothing to scroll to");
}

void test_store_tabs() {
    const auto name = [](const Button* b) { return b ? b->name : ""; };
    Button row1 = at(5, "STORE_ITEM", 96, 303, 698, 45), row0 = at(6, "STORE_ITEM", 96, 258, 698, 45);
    row0.item = row1.item = true;
    const Button shop = at(1, "BTN_SHOP", 99, 189), inventory = at(2, "BTN_INVENTORY", 357, 189), dlc = at(3, "BTN_DLC", 615, 189);
    const Buttons first = {row1, row0, inventory, selected(shop), at(4, "BTN_BACK", 50, 457)};
    require(name(menu_nav::store_tab(first, 1)) == "BTN_INVENTORY", "R1 opens the next tab, whatever the order of the buttons");
    require(!menu_nav::store_tab(first, -1), "there is none before the first");
    require(name(menu_nav::store_tab({shop, selected(inventory)}, -1)) == "BTN_SHOP", "L1 goes back");
    require(!menu_nav::store_tab({shop, selected(inventory)}, 1), "there is none after the last");
    require(name(menu_nav::store_tab({shop, selected(inventory), dlc}, 1)) == "BTN_DLC", "a third tab");
    require(!menu_nav::store_tab({row0, at(7, "BTN_NO", 50, 457), at(8, "BTN_OK", 808, 457)}, 1), "a question hides the tabs");
    require(menu_nav::first_item(first)->obj == 6 && !menu_nav::first_item({shop, inventory}), "the first entry of the list");
}

// The Bench shows three guns at a time
void test_bench_pages() {
    const auto page = [](int count, int first, int dir) {
        std::vector<menu_nav::ListEntry> guns;
        for (int i = count - 1; i >= 0; i--) guns.push_back({std::uint32_t(i + 1), 44.0f + 103.0f * float(i - first), 103.0f});
        return menu_nav::list_page(guns, 44, 353, dir);
    };
    const auto is = [](menu_nav::ListPage p, std::uint32_t first, std::uint32_t scroll_to) { return p.first == first && p.scroll_to == scroll_to; };
    require(is(page(8, 0, 1), 4, 6), "R1 shows guns 4 to 6");
    require(is(page(8, 3, 1), 6, 8), "the last page is full: 6 to 8");
    require(is(page(8, 5, 1), 0, 0), "nothing after the last");
    require(is(page(8, 5, -1), 4, 4), "L1 from there: 4 to 6 again");
    require(is(page(8, 3, -1), 1, 1) && is(page(8, 0, -1), 0, 0), "then the first three, and nothing before them");
    require(is(page(8, 1, 1), 4, 6) && is(page(8, 1, -1), 1, 1), "after scrolling by one, the pages are the same");
    require(is(page(3, 0, 1), 0, 0) && is(page(2, 0, 1), 0, 0) && is(page(0, 0, 1), 0, 0), "nothing to turn");
}

}  // namespace

int main() {
    try {
        test_starting_highlight();
        test_difficulty_follows_selection();
        test_wheel_target();
        test_store_tabs();
        test_bench_pages();
        std::cout << "Menu highlight start, difficulty selection and list wheel tests passed; no game executed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
