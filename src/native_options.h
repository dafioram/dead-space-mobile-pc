// The port's own Options screen: one place for the game's settings and the port's, over the title screen or the pause menu.
#pragma once

#include <SDL.h>

#include <functional>
#include <string>
#include <vector>

namespace native_options {

void set_requested(bool on);  // --native-options: instead of the game's own pages
void install();               // hooks (call once after the library is loaded, with the OpenGL context)
bool is_open();

// Main thread. True if the event was used up, which is nearly all of them while the screen is open.
using ToGame = std::function<bool(int x, int y, float& gx, float& gy)>;  // window position -> the game's picture
bool event(const SDL_Event& e, SDL_Window* window, const ToGame& to_game);
void pad_button(int button);      // a controller button that is no simulated key
void tap(float x, float y);       // scripted input
void draw(int width, int height);  // after the game's frame; opens the screen if Options was chosen in it

// What can be used on the screen right now, for scripts.
struct Part {
    std::string name;
    int x, y, w, h;
    bool enabled;
    int value;
    bool focused;
};
std::vector<Part> parts();

}  // namespace native_options
