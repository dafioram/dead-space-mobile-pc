// The port's own Options screen without drawing, input devices or game code: its tabs and rows, where everything is on
// the screen, what the highlight does, and what happens to changes. See native_options.cpp for the rest.
//
// Changes take effect at once but are only kept when the player says so: Model knows the value every row had when the
// screen was opened, and asks before it closes with changes.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace options {

enum class Kind { heading, choice, slider, binding };

struct Row {
    std::string id;     // unique over all tabs
    std::string label;
    Kind kind = Kind::choice;
    std::vector<std::string> choices;  // choice: value is the index
    int min = 0, max = 100, step = 5;  // slider, in percent
    int value = 0;                     // binding: the input code
    int original = 0;                  // when the screen was opened
    int standard = 0;                  // what Reset sets
    bool enabled = true;
    std::string about;                 // what it does, shown while highlighted
    std::string note;                  // shown before that: why it is greyed out

    bool selectable() const { return kind != Kind::heading; }
    bool changed() const { return selectable() && value != original; }
};

struct Tab {
    std::string label;
    std::vector<Row> rows;
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool contains(float px, float py) const { return px >= x && px < right() && py >= y && py < bottom(); }
};

// ---------------------------------------------------------------- where things are
enum Button { kBack = 0, kReset, kApply, kButtons };
constexpr int kMaxPromptButtons = 3;

// Everything in pixels of a screen w x h. Sizes follow the height, so that a wider screen only shows more around the panel.
struct Layout {
    float unit = 1;  // 1/720 of the height
    Rect panel, title, list, hint, bar;
    std::array<Rect, kButtons> buttons{};
    std::vector<Rect> tabs;
    Rect prompt, prompt_text;

    float row_height() const { return 44.0f * unit; }
    float heading_height() const { return 40.0f * unit; }
};

inline Layout layout_for(float w, float h, int tab_count) {
    Layout l;
    const float u = l.unit = h / 720.0f;
    const float panel_w = std::min(w - 24.0f * u, 1120.0f * u), panel_h = 672.0f * u;
    l.panel = {std::round((w - panel_w) * 0.5f), std::round((h - panel_h) * 0.5f), panel_w, panel_h};
    const float in = 26.0f * u, x = l.panel.x + in, inner = panel_w - 2.0f * in;
    l.title = {x, l.panel.y + 14.0f * u, inner, 40.0f * u};
    const float tab_y = l.title.bottom() + 8.0f * u, gap = 6.0f * u, n = float(std::max(1, tab_count));
    const float tab_w = (inner - gap * (n - 1.0f)) / n;
    for (int i = 0; i < tab_count; i++) l.tabs.push_back({x + float(i) * (tab_w + gap), tab_y, tab_w, 42.0f * u});
    const float button_y = l.panel.bottom() - 62.0f * u, button_w = std::min(230.0f * u, (inner - 2.0f * gap) / 3.0f);
    l.buttons[kBack] = {x, button_y, button_w, 44.0f * u};
    l.buttons[kReset] = {x + (inner - button_w) * 0.5f, button_y, button_w, 44.0f * u};
    l.buttons[kApply] = {x + inner - button_w, button_y, button_w, 44.0f * u};
    l.hint = {x, button_y - 38.0f * u, inner, 30.0f * u};
    const float list_y = tab_y + 54.0f * u;
    l.bar = {x + inner - 8.0f * u, list_y, 8.0f * u, l.hint.y - 6.0f * u - list_y};
    l.list = {x, list_y, inner - 18.0f * u, l.bar.h};
    const float prompt_w = std::min(600.0f * u, w - 40.0f * u), prompt_h = 190.0f * u;
    l.prompt = {std::round((w - prompt_w) * 0.5f), std::round((h - prompt_h) * 0.5f), prompt_w, prompt_h};
    l.prompt_text = {l.prompt.x + 24.0f * u, l.prompt.y + 24.0f * u, prompt_w - 48.0f * u, 70.0f * u};
    return l;
}

inline Rect prompt_button(const Layout& l, int i, int count) {
    const float u = l.unit, gap = 12.0f * u, in = 24.0f * u;
    const float w = (l.prompt.w - 2.0f * in - gap * float(count - 1)) / float(std::max(1, count));
    return {l.prompt.x + in + float(i) * (w + gap), l.prompt.bottom() - 68.0f * u, w, 44.0f * u};
}

// The parts of a row that change its value: the right side of it.
struct Control {
    Rect all, less, more, track;
};
inline Control control_of(const Layout& l, const Rect& row) {
    const float w = row.w * 0.46f, side = row.h;
    Control c;
    c.all = {row.right() - w, row.y, w, row.h};
    c.less = {c.all.x, row.y, side, row.h};
    c.more = {c.all.right() - side, row.y, side, row.h};
    const float number = 64.0f * l.unit;  // the percentage stands right of the track
    c.track = {c.all.x + 12.0f * l.unit, row.y, w - number - 24.0f * l.unit, row.h};
    return c;
}

// ---------------------------------------------------------------- what the player does and what follows
enum class Command { up, down, left, right, confirm, back, next_tab, previous_tab, apply };

struct Hit {
    enum Kind { nothing, outside, panel, tab, row, less, more, track, button, bar, prompt_button } kind = nothing;
    int index = -1;
    float at = 0;  // along the track or the bar, 0..1
};

struct Effect {
    enum Kind {
        none,
        moved,         // the highlight or the tab
        changed,       // `row` has a new value: put it into effect
        capture,       // `row` waits for a key or button
        reset,         // the rows of the tab were set to their standard values: put them into effect
        keep,          // close, and save what changed
        discard,       // close, and put everything back
        close,         // close; nothing changed
    } kind = none;
    Row* row = nullptr;
};

class Model {
public:
    enum class Prompt { none, keep, reset };

    std::vector<Tab> tabs;

    // Takes the values the rows have now as the ones to go back to.
    void open() {
        for (Tab& t : tabs)
            for (Row& r : t.rows) r.original = r.value;
        state_.assign(tabs.size(), {});
        for (std::size_t i = 0; i < tabs.size(); i++) state_[i].row = next_row(int(i), -1, 1);
        tab_ = header_ = 0;
        button_ = -1;
        prompt_ = Prompt::none;
    }

    int tab() const { return tab_; }
    Tab& current() { return tabs[std::size_t(tab_)]; }
    const Tab& current() const { return tabs[std::size_t(tab_)]; }
    // One of these is highlighted. A tab is when the player comes to it from the rows, or the mouse is on it; then it need not
    // be the one that is open.
    int focused_tab() const { return header_; }
    int focused_row() const { return button_ < 0 && header_ < 0 ? state_[std::size_t(tab_)].row : -1; }
    int focused_button() const { return button_; }
    Prompt prompt() const { return prompt_; }
    int prompt_choice() const { return prompt_choice_; }
    int prompt_count() const { return prompt_ == Prompt::keep ? 3 : 2; }  // Keep, Discard, Cancel / Reset, Cancel

    Row* find(std::string_view id) {
        for (Tab& t : tabs)
            for (Row& r : t.rows)
                if (r.id == id) return &r;
        return nullptr;
    }
    bool dirty() const {
        for (const Tab& t : tabs)
            for (const Row& r : t.rows)
                if (r.changed()) return true;
        return false;
    }

    Effect press(Command c, const Layout& l) {
        if (prompt_ != Prompt::none) return press_prompt(c);
        switch (c) {
        case Command::back: return leave();
        case Command::apply: return {dirty() ? Effect::keep : Effect::close};
        case Command::next_tab: return select_tab((tab_ + 1) % int(tabs.size()));
        case Command::previous_tab: return select_tab((tab_ + int(tabs.size()) - 1) % int(tabs.size()));
        case Command::up:
        case Command::down: return move(c == Command::down ? 1 : -1, l);
        case Command::left:
        case Command::right: {
            const int dir = c == Command::right ? 1 : -1;
            if (header_ >= 0) return press(dir > 0 ? Command::next_tab : Command::previous_tab, l);
            if (button_ >= 0) {
                const int b = std::clamp(button_ + dir, 0, int(kButtons) - 1);
                return std::exchange(button_, b) == b ? Effect{} : Effect{Effect::moved};
            }
            Row* r = row();
            if (!r || !r->enabled || r->kind == Kind::binding) return {};
            return set(*r, r->kind == Kind::slider ? step(*r, dir) : std::clamp(r->value + dir, 0, int(r->choices.size()) - 1));
        }
        case Command::confirm:
            if (header_ >= 0) return header_ == tab_ ? move(1, l) : select_tab(header_);
            if (button_ >= 0) return press_button(button_);
            return activate(row());
        }
        return {};
    }

    // ------------------------------------------------ mouse
    Hit hit(const Layout& l, float x, float y) const {
        if (prompt_ != Prompt::none) {
            for (int i = 0; i < prompt_count(); i++)
                if (prompt_button(l, i, prompt_count()).contains(x, y)) return {Hit::prompt_button, i};
            return {Hit::nothing};
        }
        if (!l.panel.contains(x, y)) return {Hit::outside};
        for (std::size_t i = 0; i < l.tabs.size(); i++)
            if (l.tabs[i].contains(x, y)) return {Hit::tab, int(i)};
        for (int i = 0; i < kButtons; i++)
            if (l.buttons[std::size_t(i)].contains(x, y)) return {Hit::button, i};
        if (max_scroll(l) > 0 && y >= l.bar.y && y < l.bar.bottom() && x >= l.bar.x - 6.0f * l.unit && x < l.bar.right() + 6.0f * l.unit)
            return {Hit::bar, 0, (y - l.bar.y) / l.bar.h};
        if (!l.list.contains(x, y)) return {Hit::panel};
        for (std::size_t i = 0; i < current().rows.size(); i++) {
            const Row& r = current().rows[i];
            const Rect area = row_rect(l, int(i));
            if (!r.selectable() || !area.contains(x, y)) continue;
            const Control c = control_of(l, area);
            if (r.kind == Kind::slider && x >= c.track.x - 8.0f * l.unit && x < c.track.right() + 8.0f * l.unit)
                return {Hit::track, int(i), std::clamp((x - c.track.x) / c.track.w, 0.0f, 1.0f)};
            if (r.kind == Kind::choice && c.less.contains(x, y)) return {Hit::less, int(i)};
            if (r.kind == Kind::choice && c.more.contains(x, y)) return {Hit::more, int(i)};
            return {Hit::row, int(i)};
        }
        return {Hit::panel};
    }

    Effect hover(const Hit& h) {
        switch (h.kind) {
        case Hit::row:
        case Hit::less:
        case Hit::more:
        case Hit::track: return focus_row(h.index);
        case Hit::tab:
            button_ = -1;
            return std::exchange(header_, h.index) == h.index ? Effect{} : Effect{Effect::moved};
        case Hit::button:
            header_ = -1;
            return std::exchange(button_, h.index) == h.index ? Effect{} : Effect{Effect::moved};
        case Hit::prompt_button: return std::exchange(prompt_choice_, h.index) == h.index ? Effect{} : Effect{Effect::moved};
        default: return {};
        }
    }

    Effect click(const Hit& h) {
        hover(h);
        switch (h.kind) {
        case Hit::prompt_button: return choose(h.index);
        case Hit::outside: return leave();
        case Hit::tab: return select_tab(h.index);
        case Hit::button: return press_button(h.index);
        case Hit::track: return drag(h.index, h.at);
        case Hit::less:
        case Hit::more: {
            Row& r = current().rows[std::size_t(h.index)];
            if (!r.enabled) return {};
            const int n = int(r.choices.size());  // the mouse goes round: there is no key to hold
            return set(r, (r.value + (h.kind == Hit::more ? 1 : n - 1)) % std::max(1, n));
        }
        case Hit::row: return activate(row());
        default: return {};
        }
    }

    // The mouse holds a slider: `at` is 0..1 along the track.
    Effect drag(int index, float at) {
        Row& r = current().rows[std::size_t(index)];
        if (!r.enabled || r.kind != Kind::slider) return {};
        return set(r, r.min + int(std::lround(std::clamp(at, 0.0f, 1.0f) * float(r.max - r.min))));
    }

    // ------------------------------------------------ scrolling
    float row_top(const Layout& l, int index) const {
        float y = 0;
        for (int i = 0; i < index; i++) y += height(l, current().rows[std::size_t(i)]);
        return y;
    }
    Rect row_rect(const Layout& l, int index) const {
        return {l.list.x, l.list.y + row_top(l, index) - scroll(l), l.list.w, height(l, current().rows[std::size_t(index)])};
    }
    float max_scroll(const Layout& l) const { return std::max(0.0f, row_top(l, int(current().rows.size())) - l.list.h); }
    float scroll(const Layout& l) const { return std::clamp(state_[std::size_t(tab_)].scroll * l.unit, 0.0f, max_scroll(l)); }
    void scroll_to(const Layout& l, float y) { state_[std::size_t(tab_)].scroll = std::clamp(y, 0.0f, max_scroll(l)) / l.unit; }
    void scroll_by(const Layout& l, float rows) { scroll_to(l, scroll(l) + rows * l.row_height()); }
    // The part of the bar that stands for what is on screen.
    Rect thumb(const Layout& l) const {
        const float all = row_top(l, int(current().rows.size()));
        if (max_scroll(l) <= 0) return {};
        const float h = std::max(24.0f * l.unit, l.bar.h * l.list.h / all);
        return {l.bar.x, l.bar.y + (l.bar.h - h) * scroll(l) / max_scroll(l), l.bar.w, h};
    }
    void reveal(const Layout& l) {  // scrolls just far enough to show the highlighted row
        const int i = focused_row();
        if (i < 0) return;
        float top = row_top(l, i);
        const float bottom = top + height(l, current().rows[std::size_t(i)]);
        // With the first row of a group, its heading; with the first row of all, the top.
        while (top > 0) {
            const int above = row_before(l, top);
            if (current().rows[std::size_t(above)].selectable()) break;
            top -= height(l, current().rows[std::size_t(above)]);
        }
        if (top < scroll(l)) scroll_to(l, top);
        else if (bottom > scroll(l) + l.list.h) scroll_to(l, bottom - l.list.h);
    }

private:
    struct TabState {
        int row = -1;
        float scroll = 0;  // in units, so that it survives a change of the screen's size
    };

    static float height(const Layout& l, const Row& r) { return r.selectable() ? l.row_height() : l.heading_height(); }
    int row_before(const Layout& l, float top) const {
        float y = 0;
        int i = 0;
        for (; i + 1 < int(current().rows.size()) && y + height(l, current().rows[std::size_t(i)]) < top - 0.5f; i++)
            y += height(l, current().rows[std::size_t(i)]);
        return i;
    }

    Row* row() {
        const int i = focused_row();
        return i < 0 ? nullptr : &current().rows[std::size_t(i)];
    }
    int next_row(int tab, int from, int dir) const {
        const auto& rows = tabs[std::size_t(tab)].rows;
        for (int i = from + dir; i >= 0 && i < int(rows.size()); i += dir)
            if (rows[std::size_t(i)].selectable()) return i;
        return -1;
    }
    Effect focus_row(int index) {
        const bool same = focused_row() == index;
        button_ = header_ = -1;
        state_[std::size_t(tab_)].row = index;
        return same ? Effect{} : Effect{Effect::moved};
    }
    Effect select_tab(int index) {
        if (index == tab_ || index < 0 || index >= int(tabs.size())) return {};
        tab_ = index;
        button_ = -1;
        if (header_ >= 0) header_ = index;
        return {Effect::moved};
    }
    // Up and down: the tabs, the rows, the buttons.
    Effect move(int dir, const Layout& l) {
        int next;
        if (header_ >= 0) {
            if (dir < 0) return {};
            next = next_row(tab_, -1, 1);
        } else if (button_ >= 0) {
            if (dir > 0) return {};
            next = next_row(tab_, int(current().rows.size()), -1);
        } else {
            next = next_row(tab_, state_[std::size_t(tab_)].row, dir);
        }
        if (next >= 0) {
            focus_row(next);
            reveal(l);
        } else if (dir > 0) {
            header_ = -1;
            button_ = kApply;
        } else {
            scroll_to(l, 0);
            button_ = -1;
            header_ = tab_;
        }
        return {Effect::moved};
    }

    static int step(const Row& r, int dir) {
        // To the next multiple of the step, so that a value set with the mouse comes back to round numbers.
        const int s = std::max(1, r.step), v = r.value;
        const int next = dir > 0 ? (v / s + 1) * s : (v + s - 1) / s * s - s;
        return std::clamp(next, r.min, r.max);
    }
    Effect set(Row& r, int value) {
        if (r.value == value) return {};
        r.value = value;
        return {Effect::changed, &r};
    }
    Effect activate(Row* r) {
        if (!r || !r->enabled) return {};
        if (r->kind == Kind::binding) return {Effect::capture, r};
        if (r->kind == Kind::choice && !r->choices.empty()) return set(*r, (r->value + 1) % int(r->choices.size()));
        return {};
    }

    Effect press_button(int b) {
        if (b == kBack) return leave();
        if (b == kApply) return {dirty() ? Effect::keep : Effect::close};
        return ask(Prompt::reset);
    }
    Effect leave() { return dirty() ? ask(Prompt::keep) : Effect{Effect::close}; }
    // Both questions start on an answer that loses nothing, so that a second press of the same button does no harm.
    Effect ask(Prompt p) {
        prompt_ = p;
        prompt_choice_ = p == Prompt::keep ? 0 : 1;
        return {Effect::moved};
    }
    Effect press_prompt(Command c) {
        switch (c) {
        case Command::left:
        case Command::up:
        case Command::right:
        case Command::down: {
            const int dir = c == Command::right || c == Command::down ? 1 : -1;
            const int to = std::clamp(prompt_choice_ + dir, 0, prompt_count() - 1);
            return std::exchange(prompt_choice_, to) == to ? Effect{} : Effect{Effect::moved};
        }
        case Command::confirm: return choose(prompt_choice_);
        case Command::back: return choose(prompt_count() - 1);  // Cancel
        default: return {};
        }
    }
    Effect choose(int i) {
        const Prompt p = std::exchange(prompt_, Prompt::none);
        if (i == prompt_count_of(p) - 1) return {Effect::moved};
        if (p == Prompt::keep) return {i == 0 ? Effect::keep : Effect::discard};
        for (Row& r : current().rows)
            if (r.selectable() && r.enabled) r.value = r.standard;
        return {Effect::reset};
    }
    static int prompt_count_of(Prompt p) { return p == Prompt::keep ? 3 : 2; }

    std::vector<TabState> state_;
    int tab_ = 0, header_ = -1, button_ = -1;
    Prompt prompt_ = Prompt::none;
    int prompt_choice_ = 0;
};

}  // namespace options
