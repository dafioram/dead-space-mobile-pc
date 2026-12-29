// What Survival's display shows and when (survival_hud_policy.h).
#include "survival_hud_policy.h"

#include <iostream>
#include <stdexcept>

namespace {

using namespace survival_hud;

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}
bool near(float a, float b) { return std::abs(a - b) < 0.02f; }

void colors() {
    require(combo_color(1, 0) == kCyan && combo_color(9, 1) == kCyan && combo_color(10, 0) == kGreen && combo_color(19, 0) == kGreen, "first levels");
    require(combo_color(20, 0) == kYellow && combo_color(30, 0) == kOrange && combo_color(40, 0) == kRed && combo_color(49, 1) == kRed, "later levels");
    require(combo_color(50, 0) == kGrey && combo_color(50, 1) == kWhite && combo_color(300, 1) == kWhite, "the last level goes from grey to white");
    require(mix(0xff000000u, 0xff0000ffu, 0.5f) == 0xff00007fu, "each channel is mixed on its own");
    require(level_at(10) == 0 && level_at(50) == 4 && level_at(0) == -1 && level_at(11) == -1 && level_at(60) == -1, "levels");
    require(health_style(0).size == 16 && health_style(4).size == 24 && health_style(9).color == kRed, "health");
    require(time_style(EnemyKind::Brute).size == 24 && time_style(EnemyKind::Slasher).size == 14 && time_style(EnemyKind::Unknown).size == 14, "time");
    require(credits_color(0) == kGreen && credits_color(4) == kWhite, "credits");
}

void animation() {
    Display d;
    d.hit(9);
    d.tick(80, 9);
    require(d.pulse() == 0, "an ordinary hit does not move the number");
    d.hit(10);
    require(d.pulse() == 0, "a beat starts from rest");
    d.tick(83, 10);
    require(near(d.pulse(), 1), "the first of three beats");
    d.tick(83, 10);
    require(near(d.pulse(), 0), "between the beats");
    d.hit(11);
    d.tick(83, 11);
    require(near(d.pulse(), 1), "the next hit does not stop it");
    d.tick(400, 11);
    require(d.pulse() == 0, "it ends");
    require(near(combo_look(10, 1).number_scale, 1.75f) && near(combo_look(10, 1).bar_scale, 1.75f) && near(combo_look(10, 1).alpha, 0.75f), "size of a beat");
    require(near(combo_look(50, 1).number_scale, 1.5f) && combo_look(50, 1).bar_scale == 1 && combo_look(50, 1).alpha == 1, "only the number beats at the end");

    d.hit(50);
    d.tick(250, 50);
    require(near(d.pulse(), 1), "the slow beat");
    d.hit(51);
    require(near(d.pulse(), 1), "more hits do not start it again");
    d.tick(251, 51);
    require(near(d.pulse(), 0), "back to rest");
    d.tick(250, 51);
    require(near(d.pulse(), 1), "and again");
    d.tick(10, 0);
    require(d.pulse() == 0, "a lost combo ends it");
    d.hit(1);
    d.tick(100, 1);
    require(d.pulse() == 0, "a new combo starts at rest");
}

void bonuses() {
    Display d;
    d.credits_added(50, kGreen);
    d.credits_added(0, kRed);
    d.tick(2000, 1);
    require(d.credits() == 50 && d.credits_color() == kGreen, "shown for a while, and nothing does not replace it");
    d.credits_added(100, kYellow);
    d.tick(2400, 1);
    require(d.credits() == 100, "a new one has its own time");
    d.tick(100, 1);
    require(d.credits() == 0, "then it goes");

    d.time_added(1000);
    d.tick(2000, 1);
    d.time_added(500);
    require(d.time() == 1500, "time adds up while it shows");
    d.tick(2499, 1);
    require(d.time() == 1500, "still there");
    d.tick(1, 1);
    require(d.time() == 0, "gone");
    d.time_added(5000);
    require(d.time() == 5000, "and starts anew");
    require(seconds_text(5000) == "+5" && seconds_text(500) == "+0.5" && seconds_text(1500) == "+1.5" && seconds_text(90000) == "+90", "seconds");
}

void blinking() {
    require(clock_visible(true, 20000, 0) && clock_visible(false, 5000, 100), "steady");
    require(!clock_visible(true, 19999, 5299) && clock_visible(true, 19999, 5300) && clock_visible(true, 0, 5999), "blinks at the end");
}

void floats() {
    Display d;
    const Point a{1, 2, 3}, b{4, 5, 6};
    d.add_float("+hp", health_style(0), a);
    d.add_float("+1", time_style(EnemyKind::Slasher), a);
    d.add_float("+2", time_style(EnemyKind::Lurker), b);
    require(d.floats()[0].visible() && !d.floats()[1].visible() && d.floats()[2].visible(), "a second one at the same place waits");
    d.tick(400, 1);
    require(d.floats().size() == 3 && d.floats()[1].visible(), "until it can be read");
    require(near(d.floats()[0].rise, 16) && near(d.floats()[1].rise, 4), "they rise");
    d.tick(600, 1);
    require(d.floats().size() == 1 && d.floats()[0].text == "+1", "for one second");
    d.tick(0, 1);
    d.tick(-50, 1);
    require(d.floats().size() == 1, "no time, no change");
    d.tick(300, 1);
    require(d.floats().empty(), "each");
    d.add_float("+3", {}, b);
    d.reset();
    d.add_float("+4", {}, b);
    require(d.floats().size() == 1 && d.floats()[0].visible(), "a new run has nothing left of the last one");
}

}  // namespace

int main() {
    try {
        colors();
        animation();
        bonuses();
        blinking();
        floats();
        std::cout << "survival_hud_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "survival_hud_tests: " << e.what() << '\n';
        return 1;
    }
}
