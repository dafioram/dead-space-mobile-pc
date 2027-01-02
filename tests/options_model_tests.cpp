#include "options_model.h"

#include <iostream>
#include <stdexcept>

#include "ui_text.h"

using namespace options;

namespace {

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

Row make(std::string id, Kind kind, int value, int standard) {
    Row r;
    r.id = std::move(id);
    r.kind = kind;
    r.value = value;
    r.standard = standard;
    return r;
}
Row heading(const std::string& label) {
    Row r = make("", Kind::heading, 0, 0);
    r.label = label;
    return r;
}
Row choice(std::string id, int n, int value, int standard = 0) {
    Row r = make(std::move(id), Kind::choice, value, standard);
    for (int i = 0; i < n; i++) r.choices.push_back(std::to_string(i));
    return r;
}
Row slider(std::string id, int min, int max, int value, int standard) {
    Row r = make(std::move(id), Kind::slider, value, standard);
    r.min = min;
    r.max = max;
    return r;
}
Row binding(std::string id, int code) { return make(std::move(id), Kind::binding, code, code); }

const Layout kHd = layout_for(1280, 720, 3);

Model sample() {
    Model m;
    m.tabs = {{"A", {choice("yes", 2, 0), slider("loud", 0, 100, 75, 50), choice("grey", 3, 1)}},
              {"B", {heading("Mouse"), slider("mouse", 10, 300, 100, 100), heading("Keys")}},
              {"C", {}}};
    m.tabs[0].rows[2].enabled = false;
    for (int i = 0; i < 19; i++) m.tabs[1].rows.push_back(binding("key" + std::to_string(i), 10 + i));
    m.open();
    m.press(Command::down, kHd);  // from the tabs to the first row
    return m;
}

void test_layout_on_every_screen() {
    for (const auto& [w, h] : {std::pair{1280, 1024}, {1024, 768}, {640, 480}, {1280, 720}, {1280, 800}, {1920, 1080}, {2560, 1080},
                               {3440, 1440}, {5120, 1440}, {3840, 2160}, {640, 360}}) {
        const Layout l = layout_for(float(w), float(h), 5);
        const std::string at = std::to_string(w) + "x" + std::to_string(h) + ": ";
        const auto inside = [&](const Rect& r, const Rect& of) {
            return r.w > 0 && r.h > 0 && r.x >= of.x - 0.01f && r.y >= of.y - 0.01f && r.right() <= of.right() + 0.01f &&
                   r.bottom() <= of.bottom() + 0.01f;
        };
        require(inside(l.panel, {0, 0, float(w), float(h)}), at + "the panel is on the screen");
        require(std::fabs(l.panel.x - (float(w) - l.panel.right())) <= 1.0f, at + "and in its middle");
        for (const Rect& r : {l.title, l.list, l.hint, l.bar, l.buttons[0], l.buttons[1], l.buttons[2]})
            require(inside(r, l.panel), at + "everything is in the panel");
        for (std::size_t i = 0; i < l.tabs.size(); i++) {
            require(inside(l.tabs[i], l.panel) && l.tabs[i].bottom() <= l.list.y, at + "tabs are above the list");
            require(i == 0 || l.tabs[i].x >= l.tabs[i - 1].right(), at + "tabs do not overlap");
        }
        require(l.title.bottom() <= l.tabs[0].y && l.list.bottom() <= l.hint.y && l.hint.bottom() <= l.buttons[0].y,
                at + "the parts follow each other");
        require(l.buttons[0].right() < l.buttons[1].x && l.buttons[1].right() < l.buttons[2].x, at + "buttons do not overlap");
        require(l.list.right() <= l.bar.x, at + "the bar is beside the list");
        require(l.list.h >= 8.0f * l.row_height(), at + "at least eight rows are visible");
        require(inside(l.prompt, {0, 0, float(w), float(h)}) && inside(prompt_button(l, 2, 3), l.prompt), at + "the question fits");
        const Rect row{l.list.x, l.list.y, l.list.w, l.row_height()};
        const Control c = control_of(l, row);
        require(inside(c.less, row) && inside(c.more, row) && inside(c.track, row) && c.less.right() < c.more.x, at + "the controls fit");
    }
}

void test_moving_and_changing() {
    Model m = sample();
    require(m.focused_row() == 0 && m.focused_button() < 0 && m.focused_tab() < 0, "down from the tabs is the first row");
    Effect e = m.press(Command::right, kHd);
    require(e.kind == Effect::changed && e.row->id == "yes" && e.row->value == 1, "right changes the value");
    require(m.press(Command::right, kHd).kind == Effect::none, "and stops at the last one");
    require(m.press(Command::confirm, kHd).kind == Effect::changed && m.find("yes")->value == 0, "confirm goes round");
    m.press(Command::down, kHd);
    m.find("loud")->value = 73;
    require(m.press(Command::right, kHd).row->value == 75, "a slider goes to the next multiple of its step");
    m.find("loud")->value = 73;
    require(m.press(Command::left, kHd).row->value == 70, "also downwards");
    require(m.press(Command::left, kHd).row->value == 65, "and then by whole steps");
    m.find("loud")->value = 98;
    m.press(Command::right, kHd);
    require(m.find("loud")->value == 100 && m.press(Command::right, kHd).kind == Effect::none, "never past its end");
    require(m.press(Command::confirm, kHd).kind == Effect::none, "confirm does nothing on a slider");
    m.press(Command::down, kHd);
    require(m.focused_row() == 2, "a greyed-out row can be highlighted, for its note");
    for (Command c : {Command::left, Command::right, Command::confirm})
        require(m.press(c, kHd).kind == Effect::none && m.find("grey")->value == 1, "but not changed");
    m.press(Command::down, kHd);
    require(m.focused_button() == kApply && m.focused_row() < 0, "below the last row are the buttons");
    require(m.press(Command::right, kHd).kind == Effect::none, "Apply is the last");
    m.press(Command::left, kHd);
    require(m.focused_button() == kReset, "left moves along them");
    m.press(Command::up, kHd);
    require(m.focused_row() == 2, "and up returns to the rows");
}

void test_tabs() {
    Model m = sample();
    m.press(Command::down, kHd);
    m.press(Command::next_tab, kHd);
    require(m.tab() == 1 && m.focused_row() == 1, "a tab starts on its first row, not on a heading");
    m.press(Command::down, kHd);
    require(m.focused_row() == 3, "headings are skipped");
    m.press(Command::previous_tab, kHd);
    require(m.tab() == 0 && m.focused_row() == 1, "a tab remembers its row");
    m.press(Command::previous_tab, kHd);
    require(m.tab() == 2, "tabs go round");
    require(m.focused_row() == -1 && m.press(Command::right, kHd).kind == Effect::none && m.press(Command::confirm, kHd).kind == Effect::none,
            "an empty tab does no harm");
    m.press(Command::down, kHd);
    require(m.focused_button() == kApply, "and its buttons can be reached");
    m.press(Command::up, kHd);
    require(m.focused_tab() == 2 && m.focused_button() < 0, "and left again, to the tabs");
}

void test_highlighted_tab() {
    Model m = sample();
    m.open();
    require(m.focused_tab() == 0 && m.focused_row() < 0 && m.focused_button() < 0, "starts on the first tab");
    require(m.press(Command::up, kHd).kind == Effect::none && m.focused_tab() == 0, "nothing is above it");
    require(m.press(Command::right, kHd).kind == Effect::moved && m.tab() == 1 && m.focused_tab() == 1, "right opens the next one");
    require(m.press(Command::left, kHd).kind == Effect::moved && m.tab() == 0 && m.focused_tab() == 0, "left the one before");
    require(m.press(Command::next_tab, kHd).kind == Effect::moved && m.focused_tab() == 1, "the keys for turning pages stay on the tabs");
    require(!m.dirty(), "and no value has changed");
    require(m.press(Command::confirm, kHd).kind == Effect::moved && m.focused_row() == 1 && m.focused_tab() < 0, "confirm goes to its first row");
    for (int i = 0; i < 12; i++) m.press(Command::down, kHd);
    require(m.scroll(kHd) > 0, "(scrolled down)");
    for (int i = 0; i < 13; i++) m.press(Command::up, kHd);
    require(m.focused_tab() == 1 && m.scroll(kHd) == 0, "up from the first row is the tab, with the top of the list");
    m.press(Command::down, kHd);
    m.press(Command::next_tab, kHd);
    require(m.tab() == 2 && m.focused_tab() < 0, "turning the page from a row does not go to the tabs");
    // The mouse highlights a tab before it is opened.
    const auto over = [&](const Rect& r) { return m.hit(kHd, r.x + r.w * 0.5f, r.y + r.h * 0.5f); };
    require(m.hover(over(kHd.tabs[0])).kind == Effect::moved && m.focused_tab() == 0 && m.tab() == 2, "the mouse highlights a tab");
    require(m.hover(over(kHd.tabs[0])).kind == Effect::none, "once");
    require(m.press(Command::confirm, kHd).kind == Effect::moved && m.tab() == 0 && m.focused_tab() == 0, "confirm opens it");
    m.hover(over(kHd.buttons[kReset]));
    require(m.focused_button() == kReset && m.focused_tab() < 0, "a button takes the highlight");
    m.hover(over(kHd.tabs[1]));
    require(m.focused_button() < 0 && m.focused_tab() == 1, "and gives it back");
    m.hover(over(m.row_rect(kHd, 1)));
    require(m.focused_row() == 1 && m.focused_tab() < 0, "a row too");
    m.press(Command::right, kHd);
    m.hover(over(kHd.tabs[1]));
    m.press(Command::back, kHd);
    require(m.prompt() == Model::Prompt::keep, "Back asks from the tabs as well");
    m.press(Command::back, kHd);
    require(m.focused_tab() == 1, "and Cancel returns to them");
}

void test_scrolling() {
    Model m = sample();
    require(m.max_scroll(kHd) == 0 && m.thumb(kHd).h == 0, "a short tab does not scroll");
    m.press(Command::next_tab, kHd);
    require(m.max_scroll(kHd) > 0, "a long one does");
    for (int i = 0; i < 19; i++) {
        m.press(Command::down, kHd);
        const Rect r = m.row_rect(kHd, m.focused_row());
        require(r.y >= kHd.list.y - 0.5f && r.bottom() <= kHd.list.bottom() + 0.5f, "the highlighted row stays in view going down");
        const Rect t = m.thumb(kHd);
        require(t.y >= kHd.bar.y - 0.5f && t.bottom() <= kHd.bar.bottom() + 0.5f, "the thumb stays in the bar");
    }
    require(std::fabs(m.scroll(kHd) - m.max_scroll(kHd)) < 0.5f, "the last row is at the bottom");
    for (int i = 0; i < 19; i++) {
        m.press(Command::up, kHd);
        const Rect r = m.row_rect(kHd, m.focused_row());
        require(r.y >= kHd.list.y - 0.5f && r.bottom() <= kHd.list.bottom() + 0.5f, "and going up");
    }
    require(m.scroll(kHd) == 0, "the first row shows the heading above it");
    m.scroll_by(kHd, 3);
    const float units = m.scroll(kHd) / kHd.unit;
    const Layout big = layout_for(3840, 2160, 3);
    require(std::fabs(m.scroll(big) / big.unit - units) < 0.01f, "the place survives another screen size");
    m.scroll_by(kHd, 1000);
    require(m.scroll(kHd) == m.max_scroll(kHd), "scrolling ends at the end");
    m.scroll_by(kHd, -1000);
    require(m.scroll(kHd) == 0, "and at the start");
}

void test_closing_asks() {
    Model m = sample();
    require(m.press(Command::back, kHd).kind == Effect::close, "Back without changes closes");
    require(m.press(Command::apply, kHd).kind == Effect::close, "so does Apply");
    m.press(Command::confirm, kHd);
    require(m.dirty(), "a change is noticed");
    m.press(Command::back, kHd);
    require(m.prompt() == Model::Prompt::keep && m.prompt_choice() == 0, "Back with changes asks, starting on Keep");
    require(m.press(Command::back, kHd).kind == Effect::moved && m.prompt() == Model::Prompt::none && m.dirty(),
            "a second Back only cancels the question");
    m.press(Command::back, kHd);
    require(m.press(Command::confirm, kHd).kind == Effect::keep, "a stray confirm keeps the changes");
    m.press(Command::back, kHd);
    m.press(Command::right, kHd);
    require(m.prompt_choice() == 1 && m.press(Command::confirm, kHd).kind == Effect::discard, "Discard has to be chosen");
    m.press(Command::back, kHd);
    for (Command c : {Command::apply, Command::next_tab, Command::previous_tab})
        require(m.press(c, kHd).kind == Effect::none && m.prompt() == Model::Prompt::keep && m.tab() == 0, "nothing else gets past the question");
    for (int i = 0; i < 5; i++) m.press(Command::right, kHd);
    require(m.prompt_choice() == 2 && m.press(Command::confirm, kHd).kind == Effect::moved && m.prompt() == Model::Prompt::none, "Cancel goes back");
    m.press(Command::confirm, kHd);
    require(!m.dirty() && m.press(Command::back, kHd).kind == Effect::close, "changed back by hand is no change");
}

void test_reset() {
    Model m = sample();
    m.press(Command::right, kHd);
    m.press(Command::next_tab, kHd);
    m.press(Command::right, kHd);
    m.press(Command::previous_tab, kHd);
    m.click({Hit::button, kReset});
    require(m.prompt() == Model::Prompt::reset && m.prompt_choice() == 1, "Reset asks, starting on Cancel");
    require(m.press(Command::confirm, kHd).kind == Effect::moved && m.find("yes")->value == 1, "a stray confirm resets nothing");
    m.click({Hit::button, kReset});
    m.press(Command::left, kHd);
    require(m.press(Command::confirm, kHd).kind == Effect::reset, "Reset");
    require(m.find("yes")->value == 0 && m.find("loud")->value == 50, "the tab has its standard values");
    require(m.find("grey")->value == 1, "a greyed-out row is left alone");
    require(m.find("mouse")->value == 105, "and so are the other tabs");
    require(m.dirty(), "a reset can still be discarded");
}

void test_mouse() {
    Model m = sample();
    const auto middle = [](const Rect& r) { return std::pair{r.x + r.w * 0.5f, r.y + r.h * 0.5f}; };
    const auto at = [&](const Rect& r) { const auto [x, y] = middle(r); return m.hit(kHd, x, y); };
    const Rect first = m.row_rect(kHd, 0), second = m.row_rect(kHd, 1), third = m.row_rect(kHd, 2);
    require(at(control_of(kHd, first).less).kind == Hit::less && at(control_of(kHd, first).more).kind == Hit::more, "the arrows are found");
    m.click(at(control_of(kHd, first).less));
    require(m.find("yes")->value == 1, "the left arrow goes round");
    require(m.hover(at(control_of(kHd, second).track)).kind == Effect::moved && m.focused_row() == 1, "the highlight follows the mouse");
    require(m.hover(at(control_of(kHd, second).track)).kind == Effect::none, "without repeating itself");
    const Rect track = control_of(kHd, second).track;
    const Hit h = m.hit(kHd, track.x + track.w * 0.25f, middle(track).second);
    require(h.kind == Hit::track && m.click(h).row->value == 25, "a click on the track sets the slider");
    m.drag(1, 2.0f);
    require(m.find("loud")->value == 100, "dragging stops at its end");
    require(m.hit(kHd, second.x + 5, middle(second).second).kind == Hit::row, "its label is no track");
    m.click(at(control_of(kHd, third).more));
    require(m.find("grey")->value == 1, "a greyed-out row ignores the mouse");
    require(m.click(at(kHd.tabs[1])).kind == Effect::moved && m.tab() == 1, "tabs can be clicked");
    const Hit key = m.hit(kHd, kHd.list.x + 5, middle(m.row_rect(kHd, 3)).second);
    const Effect e = m.click(key);
    require(e.kind == Effect::capture && e.row->id == "key0", "a click on a binding waits for a key");
    require(m.hit(kHd, middle(kHd.bar).first, kHd.bar.y + kHd.bar.h * 0.5f).kind == Hit::bar, "the scroll bar is found");
    // A row that is scrolled out of the list must not be hit through the buttons below it.
    const int last = int(m.current().rows.size()) - 1;
    require(m.row_rect(kHd, last).y > kHd.list.bottom(), "the last row is out of view");
    require(at(kHd.buttons[kApply]).kind == Hit::button && at(kHd.hint).kind == Hit::panel, "what covers it is hit instead");
    require(m.click(m.hit(kHd, 1, 1)).kind == Effect::moved && m.prompt() == Model::Prompt::keep, "a click outside is Back");
    require(m.hit(kHd, 1, 1).kind == Hit::nothing && m.click(m.hit(kHd, 1, 1)).kind == Effect::none, "but not while it asks");
    require(at(kHd.tabs[0]).kind == Hit::nothing, "nothing behind the question can be clicked");
    require(m.click(at(prompt_button(kHd, 1, 3))).kind == Effect::discard, "its buttons can");
}

void test_cutting_text() {
    const auto cut = [](std::string s) { return ui::drop_last_char(s), s; };
    require(cut("Ger\xc3\xa4t") == "Ger\xc3\xa4", "a plain letter goes alone, not with the one before it");
    require(cut("Ger\xc3\xa4") == "Ger", "a letter of two bytes goes whole");
    require(cut("\xe9\x9f\xb3\xe9\x87\x8f") == "\xe9\x9f\xb3" && cut("\xe9\x9f\xb3" "3") == "\xe9\x9f\xb3", "and one of three");
    require(cut("a") == "" && cut("\xc3\xa4") == "" && cut("") == "" && cut("\x80") == "", "down to nothing");
}

}  // namespace

int main() {
    try {
        test_layout_on_every_screen();
        test_moving_and_changing();
        test_tabs();
        test_highlighted_tab();
        test_scrolling();
        test_closing_asks();
        test_reset();
        test_mouse();
        test_cutting_text();
    } catch (const std::exception& e) {
        std::cerr << "options model test failed: " << e.what() << "\n";
        return 1;
    }
    std::cout << "options model tests passed\n";
}
