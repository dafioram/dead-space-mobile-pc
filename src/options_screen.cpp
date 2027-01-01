#include "options_screen.h"

#include <algorithm>
#include <cmath>

namespace options {
namespace {

using ui::Align;
using ui::Color;
using ui::Point;

// The colours of the game's own Options pages: blue panel, sky blue frame, white controls, and the navy buttons of its menus.
constexpr Color kShade{1, 6, 9, 90}, kPanelTop{19, 72, 99, 206}, kPanelBottom{14, 53, 74, 216}, kFrame{118, 191, 243, 235},
    kScan{118, 191, 243, 10}, kText{232, 235, 236, 255}, kBright{255, 255, 255, 255}, kSoft{193, 201, 204, 255},
    kDim{135, 176, 198, 120}, kLit{35, 120, 149, 235}, kTab{18, 43, 59, 205}, kTabActive{67, 125, 160, 235}, kButton{15, 40, 61, 225},
    kButtonEdge{135, 176, 198, 255}, kTrack{16, 46, 64, 235}, kFill{118, 191, 243, 255}, kWarm{255, 196, 92, 255};
constexpr Uint32 kFadeMs = 130;

Rect inset(const Rect& r, float d) { return {r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d}; }

// A rectangle with its top left and bottom right corners cut off, as the game's buttons have.
std::vector<Point> cut(const Rect& r, float c) {
    return {{r.x + c, r.y}, {r.right(), r.y}, {r.right(), r.bottom() - c}, {r.right() - c, r.bottom()}, {r.x, r.bottom()}, {r.x, r.y + c}};
}

}  // namespace

void Screen::open() {
    model.open();
    capturing = nullptr;
    held_slider_ = -1;
    held_bar_ = false;
    opened_ = SDL_GetTicks();
}

void Screen::act(const Effect& e) {
    if (e.kind != Effect::none && on_effect) on_effect(e);
}

void Screen::press(Command c) { act(model.press(c, layout_)); }

void Screen::tap(float x, float y) { act(model.click(model.hit(layout_, x, y))); }

void Screen::event(const SDL_Event& e, float x, float y) {
    switch (e.type) {
    case SDL_KEYDOWN: {
        const auto once = [&](Command c) { if (!e.key.repeat) press(c); };
        switch (e.key.keysym.sym) {
        case SDLK_UP: case SDLK_w: press(Command::up); break;
        case SDLK_DOWN: case SDLK_s: press(Command::down); break;
        case SDLK_LEFT: case SDLK_a: press(Command::left); break;
        case SDLK_RIGHT: case SDLK_d: press(Command::right); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: once(Command::confirm); break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: once(Command::back); break;
        case SDLK_TAB: once(e.key.keysym.mod & KMOD_SHIFT ? Command::previous_tab : Command::next_tab); break;
        case SDLK_PAGEDOWN: once(Command::next_tab); break;
        case SDLK_PAGEUP: once(Command::previous_tab); break;
        default: break;
        }
        break;
    }
    case SDL_MOUSEMOTION:
        if (held_slider_ >= 0) {
            const Control c = control_of(layout_, model.row_rect(layout_, held_slider_));
            act(model.drag(held_slider_, (x - c.track.x) / c.track.w));
        } else if (held_bar_) {
            const Rect t = model.thumb(layout_);
            if (layout_.bar.h > t.h) model.scroll_to(layout_, (y - bar_grip_ - layout_.bar.y) / (layout_.bar.h - t.h) * model.max_scroll(layout_));
        } else {
            act(model.hover(model.hit(layout_, x, y)));
        }
        break;
    case SDL_MOUSEBUTTONDOWN: {
        if (e.button.button != SDL_BUTTON_LEFT) break;
        const Hit h = model.hit(layout_, x, y);
        if (h.kind == Hit::bar) {
            const Rect t = model.thumb(layout_);
            held_bar_ = true;
            bar_grip_ = y >= t.y && y < t.bottom() ? y - t.y : t.h * 0.5f;  // beside the thumb: it jumps there
            model.scroll_to(layout_, (y - bar_grip_ - layout_.bar.y) / std::max(1.0f, layout_.bar.h - t.h) * model.max_scroll(layout_));
            break;
        }
        if (h.kind == Hit::track && model.current().rows[std::size_t(h.index)].enabled) held_slider_ = h.index;
        act(model.click(h));
        break;
    }
    case SDL_MOUSEBUTTONUP:
        if (e.button.button == SDL_BUTTON_LEFT) held_slider_ = -1, held_bar_ = false;
        break;
    case SDL_MOUSEWHEEL:
        if (model.prompt() == Model::Prompt::none) model.scroll_by(layout_, -2.0f * float(e.wheel.y));
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- drawing
// Text that is never wider than its place: smaller first, then cut.
void Screen::fitted(float x, float y, float size, const std::string& text, float width, Color color, Align align) {
    float w = painter.text_width(size, text);
    // (Letters have whole widths, so the text does not shrink exactly as its size does.)
    for (const float smallest = size * 0.7f; w > width && size > smallest; w = painter.text_width(size, text))
        size = std::max(smallest, std::min(size * width / w, size * 0.98f));
    if (w <= width) return painter.text(x, y, size, text, color, align);
    std::string cut_text = text;
    while (!cut_text.empty() && painter.text_width(size, cut_text + "...") > width) {
        do cut_text.pop_back();
        while (!cut_text.empty() && (static_cast<unsigned char>(cut_text.back()) & 0xc0) == 0x80);
        if (!cut_text.empty() && static_cast<unsigned char>(cut_text.back()) >= 0xc0) cut_text.pop_back();
    }
    painter.text(x, y, size, cut_text + "...", color, align);
}

void Screen::draw_button(const Rect& r, const std::string& label, bool focused) {
    const float u = layout_.unit;
    const auto shape = cut(r, 10.0f * u);
    painter.polygon(shape, focused ? kTabActive : kButton, focused ? kTabActive.faded(0.8f) : kButton.faded(0.85f));
    painter.outline(shape, (focused ? 2.5f : 1.5f) * u, focused ? kBright : kButtonEdge);
    fitted(r.x + r.w * 0.5f, r.y + r.h * 0.5f + 7.5f * u, 22.0f * u, label, r.w - 24.0f * u, focused ? kBright : kButtonEdge, Align::center);
}

void Screen::draw_row(int index, const Rect& r) {
    const Row& row = model.current().rows[std::size_t(index)];
    const float u = layout_.unit, base = r.y + r.h * 0.5f + 7.0f * u, size = 21.0f * u;
    if (!row.selectable()) {
        painter.text(r.x + 4.0f * u, r.bottom() - 10.0f * u, 17.0f * u, row.label, kFrame);
        const float from = r.x + 16.0f * u + painter.text_width(17.0f * u, row.label);
        painter.rect(from, r.bottom() - 16.0f * u, r.right() - from, std::max(1.0f, u), kDim);
        return;
    }
    const bool focused = model.focused_row() == index && model.prompt() == Model::Prompt::none;
    const Color text = !row.enabled ? kText.faded(0.35f) : focused ? kBright : kText;
    if (focused) {
        const Rect bar = inset(r, 2.0f * u);
        painter.polygon(cut(bar, 8.0f * u), kLit, kLit.faded(0.8f));
        painter.rect(bar.x, bar.y + 8.0f * u, 3.0f * u, bar.h - 8.0f * u, kBright);
    }
    const Control c = control_of(layout_, r);
    fitted(r.x + 18.0f * u, base, size, row.label, c.all.x - r.x - 30.0f * u, text);
    if (row.changed()) {  // not kept yet
        const float x = c.all.x - 8.0f * u, y = r.y + r.h * 0.5f, d = 4.0f * u;
        painter.polygon({{x, y - d}, {x + d, y}, {x, y + d}, {x - d, y}}, kWarm);
    }
    const float middle = r.y + r.h * 0.5f;
    if (row.kind == Kind::choice) {
        const std::string& value = row.value >= 0 && row.value < int(row.choices.size()) ? row.choices[std::size_t(row.value)] : texts.cancel;
        fitted(c.all.x + c.all.w * 0.5f, base, size, value, c.more.x - c.less.right() - 8.0f * u, text, Align::center);
        const Color arrow = row.enabled ? (focused ? kBright : kText) : kDim.faded(0.5f);
        const float w = 6.0f * u, h = 8.0f * u;
        for (int side : {-1, 1}) {
            const Rect& a = side < 0 ? c.less : c.more;
            const float x = a.x + a.w * 0.5f;
            painter.polygon({{x + float(side) * w, middle}, {x - float(side) * w, middle + h}, {x - float(side) * w, middle - h}}, arrow);
        }
    } else if (row.kind == Kind::slider) {
        const float part = row.max > row.min ? std::clamp(float(row.value - row.min) / float(row.max - row.min), 0.0f, 1.0f) : 0.0f;
        const float h = 6.0f * u, x = c.track.x + c.track.w * part, fade = row.enabled ? 1.0f : 0.35f;
        painter.rect(c.track.x, middle - h * 0.5f, c.track.w, h, kTrack.faded(fade));
        painter.rect(c.track.x, middle - h * 0.5f, c.track.w * part, h, kFill.faded(fade * (focused ? 1.0f : 0.75f)));
        const float kw = 5.0f * u, kh = 11.0f * u;
        painter.polygon({{x - kw, middle - kh}, {x + kw, middle - kh}, {x + kw, middle + kh}, {x - kw, middle + kh}}, (focused ? kBright : kText).faded(fade));
        painter.text(r.right() - 10.0f * u, base, size * 0.92f, std::to_string(row.value) + "%", text, Align::right);
    } else {
        const bool waiting = capturing == &row;
        const Rect box = {c.all.x + 4.0f * u, r.y + 6.0f * u, c.all.w - 8.0f * u, r.h - 12.0f * u};
        painter.polygon(cut(box, 7.0f * u), kTab);
        painter.outline(cut(box, 7.0f * u), 1.5f * u, waiting ? kWarm : focused ? kBright : kDim);
        const std::string name = waiting ? texts.press_key : binding_name ? binding_name(row) : std::to_string(row.value);
        const bool dark = waiting && (SDL_GetTicks() / 400) % 2;
        fitted(box.x + box.w * 0.5f, base, size, name, box.w - 16.0f * u, waiting ? kWarm.faded(dark ? 0.55f : 1.0f) : text, Align::center);
    }
}

// What the highlighted row or button does; on the tabs, how to get around.
std::string Screen::hint() const {
    if (capturing) return (pad ? texts.pad_start : "Esc") + ": " + texts.cancel;
    if (const int button = model.focused_button(); button >= 0)
        return button == kBack ? texts.about_back : button == kReset ? texts.about_reset : texts.about_apply;
    if (const int focused = model.focused_row(); focused >= 0) {
        const Row& row = model.current().rows[std::size_t(focused)];
        std::string text = row.note.empty() || row.about.empty() ? row.note + row.about : row.note + " " + row.about;
        if (const std::size_t at = text.find('%'); at != std::string::npos) text.replace(at, 1, pad ? texts.pad_a : "Enter");
        return text;
    }
    if (pad) return "Left / Right: change    " + texts.pad_lb + " / " + texts.pad_rb + ": page    " + texts.pad_x + ": " + texts.apply + "    " +
                    texts.pad_b + ": " + texts.back;
    return "Left / Right: change    Tab: page    Esc: " + texts.back;
}

void Screen::draw(int width, int height) {
    layout_ = layout_for(float(width), float(height), int(model.tabs.size()));
    const Layout& l = layout_;
    const float u = l.unit;
    painter.begin(width, height);
    const float shown = std::min(1.0f, float(SDL_GetTicks() - opened_) / float(kFadeMs));
    painter.rect(0, 0, float(width), float(height), kShade.faded(shown));

    const auto frame = cut(l.panel, 26.0f * u);
    painter.polygon(frame, kPanelTop.faded(shown), kPanelBottom.faded(shown));
    for (float y = l.panel.y + 28.0f * u; y < l.panel.bottom() - 28.0f * u; y += std::max(4.0f, std::round(4.0f * u)))
        painter.rect(l.panel.x, y, l.panel.w, std::max(1.0f, std::round(u)), kScan.faded(shown));
    painter.outline(frame, 2.0f * u, kFrame.faded(shown));
    if (shown < 1.0f) return painter.end();

    painter.text(l.title.x + 14.0f * u, l.title.y + 30.0f * u, 30.0f * u, "// " + texts.title, kBright);
    for (std::size_t i = 0; i < l.tabs.size(); i++) {
        const bool active = int(i) == model.tab(), focused = model.focused_tab() == int(i) && model.prompt() == Model::Prompt::none;
        const auto shape = cut(l.tabs[i], 9.0f * u);
        painter.polygon(shape, active ? kTabActive : kTab, active ? kTabActive.faded(0.65f) : kTab.faded(0.6f));
        if (focused) painter.polygon(shape, kLit, kLit.faded(0.8f));
        painter.outline(shape, (focused ? 2.5f : 1.5f) * u, active || focused ? kBright : kDim);
        fitted(l.tabs[i].x + l.tabs[i].w * 0.5f, l.tabs[i].y + 28.5f * u, 21.0f * u, model.tabs[i].label, l.tabs[i].w - 20.0f * u,
               active || focused ? kBright : kSoft, Align::center);
    }

    painter.clip(l.list.x, l.list.y, l.list.w, l.list.h);
    for (int i = 0; i < int(model.current().rows.size()); i++) {
        const Rect r = model.row_rect(l, i);
        if (r.bottom() > l.list.y && r.y < l.list.bottom()) draw_row(i, r);
    }
    painter.clip(0, 0, 0, 0);
    if (const Rect thumb = model.thumb(l); thumb.h > 0) {
        painter.rect(l.bar.x, l.bar.y, l.bar.w, l.bar.h, kTrack.faded(0.6f));
        painter.rect(thumb.x, thumb.y, thumb.w, thumb.h, held_bar_ ? kBright : kFill);
    }

    fitted(l.hint.x + 14.0f * u, l.hint.y + 21.0f * u, 17.0f * u, hint(), l.hint.w - 28.0f * u, kSoft);

    const std::string* labels[] = {&texts.back, &texts.reset, &texts.apply};
    for (int i = 0; i < kButtons; i++)
        draw_button(l.buttons[std::size_t(i)], *labels[i], model.focused_button() == i && model.prompt() == Model::Prompt::none);

    if (model.prompt() != Model::Prompt::none) {
        painter.polygon(frame, {2, 8, 12, 170});
        const auto box = cut(l.prompt, 18.0f * u);
        painter.polygon(box, {18, 64, 90, 250}, {13, 46, 66, 250});
        painter.outline(box, 2.0f * u, kFrame);
        const bool keep = model.prompt() == Model::Prompt::keep;
        fitted(l.prompt.x + l.prompt.w * 0.5f, l.prompt_text.y + 42.0f * u, 24.0f * u, keep ? texts.keep_question : texts.reset_question,
               l.prompt_text.w, kBright, Align::center);
        const std::string* keep_labels[] = {&texts.keep, &texts.discard, &texts.cancel};
        const std::string* reset_labels[] = {&texts.reset, &texts.cancel};
        for (int i = 0; i < model.prompt_count(); i++)
            draw_button(prompt_button(l, i, model.prompt_count()), keep ? *keep_labels[i] : *reset_labels[i], model.prompt_choice() == i);
    }
    painter.end();
}

}  // namespace options
