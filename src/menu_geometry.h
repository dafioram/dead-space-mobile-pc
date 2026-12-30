// Main-menu bottom-bar visual references and geometry (480 x 320 minimum).
#pragma once

#include <algorithm>
#include <array>
#include <string_view>

namespace menu_nav {

// Pixels per layout unit. The game always fits its 320-unit-high layouts to the screen height, so a
// screen narrower than 3:2 (4:3, 5:4) shows fewer than 480 units across.
inline float ui_scale(int screen_h) { return float(screen_h) / 320.0f; }

// The width of the screen in layout units, for code of the game that wants a whole number: an even one, so that the middle is
// one too.
inline int layout_width(int screen_w, int screen_h) { return 2 * int(float(screen_w) * 0.5f / ui_scale(screen_h) + 0.5f); }

inline const char* main_menu_child_layout(std::string_view original, bool extras) {
    if (original == "UI_BUTTON_MAIN_OFF")
        return extras ? "UI_BUTTON_MAIN_PORT_EXTRAS_OFF" : "UI_BUTTON_MAIN_PORT_OFF";
    if (original == "UI_BUTTON_MAIN_ON")
        return extras ? "UI_BUTTON_MAIN_PORT_EXTRAS_ON" : "UI_BUTTON_MAIN_PORT_ON";
    return nullptr;
}

struct MenuRect {
    float x, y, w, h;
    bool contains(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

struct MainMenuBar {
    // Play, Options, Info, Extras, Quit; y is anchored 52 units above the bottom.
    std::array<float, 5> x;
    float scale;

    MenuRect quit_local_rect() const {
        // Quit is a child of Extras' animated layout, sharing its exact fade phase.
        return {x[4] - x[3] + 4 * scale, 4, 109 * scale, 31};
    }

    MenuRect quit_rect(float layout_height) const {
        auto r = quit_local_rect();
        r.x += x[3];
        r.y += layout_height - 52;
        return r;
    }

    MenuRect quit_icon_rect() const {
        // The existing 18 x 18 close icon, centred in the 29 x 31 icon well.
        return {5.5f * scale, 6.5f, 18 * scale, 18};
    }
};

inline MainMenuBar main_menu_bar(float layout_width) {
    // Keep the established positions when the middle gap can hold Info.
    if (layout_width >= 599)
        return {{{10, 118, (layout_width - 137) * 0.5f, layout_width - 255, layout_width - 146}}, 1};
    // At narrower aspect ratios that gap is too small. Fit five buttons as a row,
    // preserving their height and scaling only horizontal artwork/placement.
    float scale = std::min(1.0f, (layout_width - 20) / 565);
    float pitch = 113 * scale, left = (layout_width - 5 * pitch) * 0.5f;
    return {{{left, left + pitch, left + 2 * pitch, left + 3 * pitch, left + 4 * pitch}}, scale};
}

}  // namespace menu_nav
