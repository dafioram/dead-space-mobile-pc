// The console's /spawn_NAME[_COUNT]: which enemy, and how many. No game needed, for unit tests.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <string>

namespace console_spawn {

inline constexpr int kMaxCount = 20;
inline constexpr const char* kEnemies[] = {"slasher",      "lurker",      "brute",      "exploder",      "pregnant",     "swarm", "boss",
                                           "uber_slasher", "uber_lurker", "uber_brute", "uber_exploder", "uber_pregnant"};
inline constexpr const char* kNames = "slasher lurker brute exploder pregnant swarm boss, or uber_ and one of the first five";

// "slasher", "uber_slasher", "slasher_4", "slasher4", "slasher_x4". false + message if malformed.
inline bool parse(const std::string& a, std::string& name, int& count, std::string& err) {
    count = 1;
    for (const char* e : kEnemies) {
        const std::string n = e;
        if (a.rfind(n, 0) != 0) continue;
        std::string rest = a.substr(n.size());
        if (!rest.empty() && rest[0] == '_') rest.erase(0, 1);
        if (!rest.empty() && rest[0] == 'x') rest.erase(0, 1);
        if (!rest.empty()) {
            char* end = nullptr;
            const long v = std::strtol(rest.c_str(), &end, 10);
            if (!end || *end || v < 1) {
                err = "count must be 1 to " + std::to_string(kMaxCount) + ", e.g. /spawn_" + n + "_4";
                return false;
            }
            count = int(std::min<long>(v, kMaxCount));
        }
        name = n;
        return true;
    }
    err = a.empty() ? std::string("which enemy? /spawn_NAME_COUNT, NAME: ") + kNames : "unknown enemy '" + a + "' (" + kNames + ")";
    return false;
}

}  // namespace console_spawn
