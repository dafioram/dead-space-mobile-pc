// Draws the port's own Options screen and turns events into what the player wants. What the rows are, and what a change
// does, is up to its owner (native_options.cpp).
#pragma once

#include <SDL.h>

#include <functional>
#include <string>

#include "options_model.h"
#include "ui_painter.h"

namespace options {

struct Texts {  // in the game's language where the game has them
    std::string title = "Options", back = "Back", reset = "Reset", apply = "Apply";
    std::string keep_question = "Keep the changes?", keep = "Keep", discard = "Discard", cancel = "Cancel";
    std::string reset_question = "Set everything on this page back to its standard value?";
    std::string press_key = "Press a key...";
    std::string about_back = "Closes the options. Asks first if you have changed something.";
    std::string about_reset = "Sets this page back to its standard values. Asks first.";
    std::string about_apply = "Keeps the changes and closes the options.";
    std::string pad_a = "A", pad_b = "B", pad_x = "X", pad_start = "Start", pad_lb = "LB", pad_rb = "RB";
};

class Screen {
public:
    Model model;
    Texts texts;
    ui::Painter painter;
    std::function<void(const Effect&)> on_effect;
    std::function<std::string(const Row&)> binding_name;  // of a binding row's value

    void open();
    // One event while the screen is open and no binding waits for a key. `x`, `y`: where the mouse is in the game's picture.
    void event(const SDL_Event& e, float x, float y);
    void press(Command c);
    void tap(float x, float y);  // a complete click
    const Row* capturing = nullptr;  // the row that waits for a key
    bool pad = false;                // the controller was used last: its buttons are named in the hints

    void draw(int width, int height);
    const Layout& layout() const { return layout_; }

private:
    void act(const Effect& e);
    std::string hint() const;  // the line at the bottom
    void draw_row(int index, const Rect& r);
    void draw_button(const Rect& r, const std::string& label, bool focused);
    void fitted(float x, float y, float size, const std::string& text, float width, ui::Color color, ui::Align align = ui::Align::left);

    Layout layout_;
    int held_slider_ = -1;
    bool held_bar_ = false;
    float bar_grip_ = 0;
    Uint32 opened_ = 0;
};

}  // namespace options
