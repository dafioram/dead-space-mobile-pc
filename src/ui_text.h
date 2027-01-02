// Reading UTF-8, for the code that draws text itself.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace ui {

// The character at `i`, which moves on to the next one. Meant for the port's and the game's own texts: nothing is checked
// beyond never reading past the end. Characters outside the Basic Multilingual Plane come out as one unknown character.
inline char32_t next_char(std::string_view s, std::size_t& i) {
    const auto byte = [&](std::size_t k) { return k < s.size() ? static_cast<unsigned char>(s[k]) : 0u; };
    const unsigned a = byte(i++);
    if (a < 0x80) return a;
    if (a < 0xe0) return char32_t((a & 0x1f) << 6 | (byte(i++) & 0x3f));
    const unsigned b = byte(i++), c = byte(i++);
    if (a < 0xf0) return char32_t((a & 0x0f) << 12 | (b & 0x3f) << 6 | (c & 0x3f));
    i++;
    return U'\ufffd';
}

inline void append_utf8(std::string& to, char32_t c) {
    if (c < 0x80) to += char(c);
    else if (c < 0x800) to += {char(0xc0 | (c >> 6)), char(0x80 | (c & 0x3f))};
    else to += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 0x3f)), char(0x80 | (c & 0x3f))};
}

// Removes the last character, all bytes of it.
inline void drop_last_char(std::string& s) {
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xc0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

}  // namespace ui
