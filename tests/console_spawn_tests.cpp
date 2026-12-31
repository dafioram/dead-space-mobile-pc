#include "console_spawn.h"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void accepts(const std::string& text, const std::string& name, int count) {
    std::string got, err;
    int n = 0;
    require(console_spawn::parse(text, got, n, err) && got == name && n == count, "/spawn_" + text);
}

void refuses(const std::string& text) {
    std::string got, err;
    int n = 0;
    require(!console_spawn::parse(text, got, n, err) && !err.empty(), "/spawn_" + text + " must be refused");
}

}  // namespace

int main() {
    try {
        for (const char* name : console_spawn::kEnemies) {
            const std::string n = name;
            accepts(n, n, 1);
            accepts(n + "_4", n, 4);
            accepts(n + "4", n, 4);
            accepts(n + "_x4", n, 4);
            accepts(n + "_500", n, console_spawn::kMaxCount);
            refuses(n + "_0");
            refuses(n + "_many");
        }
        for (const char* text : {"", "uber", "uber_", "uber_swarm", "uber_boss", "slasher_uber", "vandal"}) refuses(text);
        std::cout << "console spawn tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
