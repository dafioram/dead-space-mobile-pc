// The outlines of OpenType fonts that keep them in a 'CFF ' table instead of 'glyf': the game's Japanese font is one.
// Adobe Technical Notes 5176 (the table) and 5177 (the outlines, "Type 2 charstrings"). No hinting.
#include "companion_font.h"

#include <algorithm>
#include <array>

namespace companion {
namespace {

constexpr int kCurveSteps = 8;
constexpr int kMaxCalls = 10;          // subroutines inside each other, as the format allows
constexpr int kMaxOperators = 20000;   // no real character comes near; a damaged file must end
constexpr std::size_t kMaxStack = 48;

}  // namespace

Font::Index Font::cff_index(std::size_t at) const {
    Index index;
    index.count = u16(at);
    if (!index.count) return index.end = at + 2, index;
    index.offset_size = u8(at + 2);
    if (index.offset_size < 1 || index.offset_size > 4) return {};
    index.offsets = at + 3;
    index.data = index.offsets + std::size_t(index.count + 1) * std::size_t(index.offset_size) - 1;
    index.end = index.data + cff_offset(index, index.count);
    return index;
}

std::size_t Font::cff_offset(const Index& index, int i) const {
    std::size_t v = 0;
    for (int k = 0; k < index.offset_size; ++k)
        v = v << 8 | u8(index.offsets + std::size_t(i) * std::size_t(index.offset_size) + std::size_t(k));
    return v;
}

Font::Table Font::cff_item(const Index& index, int i) const {
    if (i < 0 || i >= index.count) return {};
    const std::size_t from = cff_offset(index, i), to = cff_offset(index, i + 1);
    if (from < 1 || to < from || index.data + to > data_.size()) return {};
    return {index.data + from, to - from};
}

// The first two numbers given to an operator of a dictionary; false if it is not there. Two-byte operators are 1200 + the second.
bool Font::cff_entry(Table dict, int wanted, std::array<int, 2>& out) const {
    std::array<int, 2> v{};
    std::size_t n = 0;
    for (std::size_t at = dict.offset; at < dict.offset + dict.size;) {
        const int b = u8(at++);
        if (b <= 21) {
            const int op = b == 12 ? 1200 + u8(at++) : b;
            if (op == wanted) return out = v, n > 0;
            v = {};
            n = 0;
            continue;
        }
        int number = 0;
        if (b == 28) number = s16(at), at += 2;
        else if (b == 29) number = int(u32(at)), at += 4;
        else if (b == 30) {  // a real number: none of the entries read here is one
            while (at < dict.offset + dict.size && (u8(at) & 0x0f) != 0x0f && u8(at) >> 4 != 0x0f) ++at;
            ++at;
        } else if (b >= 32 && b <= 246) number = b - 139;
        else if (b >= 247 && b <= 250) number = (b - 247) * 256 + u8(at++) + 108;
        else if (b >= 251 && b <= 254) number = -(b - 251) * 256 - u8(at++) - 108;
        if (n < v.size()) v[n] = number;
        ++n;
    }
    return false;
}

Font::Index Font::cff_local_subrs(Table dict) const {
    std::array<int, 2> range{}, subrs{};
    if (!cff_entry(dict, 18, range) || range[0] <= 0 || range[1] <= 0) return {};
    const Table priv{cff_ + std::size_t(range[1]), std::size_t(range[0])};
    if (priv.offset + priv.size > data_.size() || !cff_entry(priv, 19, subrs) || subrs[0] <= 0) return {};
    return cff_index(priv.offset + std::size_t(subrs[0]));
}

bool Font::load_cff(Table table) {
    cff_ = table.offset;
    const Index names = cff_index(cff_ + u8(cff_ + 2));
    const Index tops = cff_index(names.end), strings = cff_index(tops.end);
    cff_global_ = cff_index(strings.end);
    const Table top = cff_item(tops, 0);
    std::array<int, 2> at{};
    if (!names.end || !tops.end || !strings.end || !top.size || !cff_entry(top, 17, at) || at[0] <= 0) return false;
    cff_glyphs_ = cff_index(cff_ + std::size_t(at[0]));
    if (cff_entry(top, 1236, at) && at[0] > 0) {  // a large font has several sets of subroutines
        const Index sets = cff_index(cff_ + std::size_t(at[0]));
        for (int i = 0; i < std::min(sets.count, 256); ++i) cff_local_.push_back(cff_local_subrs(cff_item(sets, i)));
        if (cff_entry(top, 1237, at) && at[0] > 0) cff_select_ = cff_ + std::size_t(at[0]);
    } else {
        cff_local_.push_back(cff_local_subrs(top));
    }
    return cff_glyphs_.count > 0;
}

std::size_t Font::cff_set_of(int glyph) const {
    if (!cff_select_) return 0;
    if (u8(cff_select_) == 0) return u8(cff_select_ + 1 + std::size_t(glyph));
    if (u8(cff_select_) != 3) return 0;
    int lo = 0, hi = u16(cff_select_ + 1) - 1;  // ranges: first glyph, set
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (u16(cff_select_ + 3 + 3 * std::size_t(mid)) <= glyph) lo = mid;
        else hi = mid - 1;
    }
    return u8(cff_select_ + 5 + 3 * std::size_t(lo));
}

void Font::outline_cff(int glyph, float scale, std::vector<Segment>& out) const {
    const Table start = cff_item(cff_glyphs_, glyph);
    const std::size_t set = cff_set_of(glyph);
    const Index none, &local = set < cff_local_.size() ? cff_local_[set] : none;

    std::vector<float> stack;
    Point pen{0, 0};
    int stems = 0, operators = 0;
    bool width_seen = false, done = false;

    const auto move = [&](float dx, float dy) {
        pen = {pen.x + dx, pen.y + dy};
        out.push_back({{pen.x * scale, pen.y * scale}});
    };
    const auto line = [&](float dx, float dy) {
        if (out.empty()) move(0, 0);
        pen = {pen.x + dx, pen.y + dy};
        out.back().push_back({pen.x * scale, pen.y * scale});
    };
    const auto curve = [&](float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
        if (out.empty()) move(0, 0);
        const Point a = pen, b{a.x + dx1, a.y + dy1}, c{b.x + dx2, b.y + dy2}, d{c.x + dx3, c.y + dy3};
        for (int i = 1; i <= kCurveSteps; ++i) {
            const float t = float(i) / kCurveSteps, u = 1.0f - t;
            const float k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
            out.back().push_back({(k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x) * scale, (k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y) * scale});
        }
        pen = d;
    };
    const auto v = [&](std::size_t i) { return i < stack.size() ? stack[i] : 0.0f; };
    // The first operator that takes numbers may have the character's width before them.
    const auto drop_width = [&](bool extra) {
        if (!width_seen && extra && !stack.empty()) stack.erase(stack.begin());
        width_seen = true;
    };

    const auto run = [&](const auto& self, Table code, int depth) -> void {
        for (std::size_t at = code.offset; at < code.offset + code.size && !done;) {
            const int b = u8(at++);
            if (b >= 32 || b == 28) {
                float number;
                if (b == 28) number = s16(at), at += 2;
                else if (b <= 246) number = float(b - 139);
                else if (b <= 250) number = float((b - 247) * 256 + u8(at++) + 108);
                else if (b <= 254) number = float(-(b - 251) * 256 - u8(at++) - 108);
                else number = float(std::int32_t(u32(at))) / 65536.0f, at += 4;
                if (stack.size() < kMaxStack) stack.push_back(number);
                continue;
            }
            if (++operators > kMaxOperators) done = true;
            const std::size_t n = stack.size();
            std::size_t i = 0;
            switch (b) {
            case 1: case 3: case 18: case 23:  // stems
                drop_width(n % 2 != 0);
                stems += int(stack.size() / 2);
                break;
            case 19: case 20:  // masks; numbers before one are stems
                drop_width(n % 2 != 0);
                stems += int(stack.size() / 2);
                at += std::size_t(stems + 7) / 8;
                break;
            case 21: drop_width(n > 2); move(v(0), v(1)); break;
            case 22: drop_width(n > 1); move(v(0), 0); break;
            case 4: drop_width(n > 1); move(0, v(0)); break;
            case 5: for (; i + 1 < n; i += 2) line(v(i), v(i + 1)); break;
            case 6: case 7:
                for (bool across = b == 6; i < n; ++i, across = !across) line(across ? v(i) : 0, across ? 0 : v(i));
                break;
            case 8: for (; i + 5 < n; i += 6) curve(v(i), v(i + 1), v(i + 2), v(i + 3), v(i + 4), v(i + 5)); break;
            case 24:
                for (; i + 7 < n; i += 6) curve(v(i), v(i + 1), v(i + 2), v(i + 3), v(i + 4), v(i + 5));
                line(v(i), v(i + 1));
                break;
            case 25:
                for (; i + 7 < n; i += 2) line(v(i), v(i + 1));
                curve(v(i), v(i + 1), v(i + 2), v(i + 3), v(i + 4), v(i + 5));
                break;
            case 26: {
                float dx = n % 4 ? v(i++) : 0;
                for (; i + 3 < n; i += 4, dx = 0) curve(dx, v(i), v(i + 1), v(i + 2), 0, v(i + 3));
                break;
            }
            case 27: {
                float dy = n % 4 ? v(i++) : 0;
                for (; i + 3 < n; i += 4, dy = 0) curve(v(i), dy, v(i + 1), v(i + 2), v(i + 3), 0);
                break;
            }
            case 30: case 31:  // starts along one axis and ends along the other, in turns
                for (bool across = b == 31; i + 3 < n; i += 4, across = !across) {
                    const float last = n - i == 5 ? v(i + 4) : 0;
                    if (across) curve(v(i), 0, v(i + 1), v(i + 2), last, v(i + 3));
                    else curve(0, v(i), v(i + 1), v(i + 2), v(i + 3), last);
                }
                break;
            case 10: case 29: {
                if (stack.empty() || depth >= kMaxCalls) break;
                const Index& subrs = b == 10 ? local : cff_global_;
                const int bias = subrs.count < 1240 ? 107 : subrs.count < 33900 ? 1131 : 32768;
                const int which = int(stack.back()) + bias;
                stack.pop_back();
                self(self, cff_item(subrs, which), depth + 1);
                continue;  // (the numbers stay)
            }
            case 11: return;
            case 14: done = true; break;
            case 12:
                switch (u8(at++)) {  // curves that are nearly flat
                case 34: curve(v(0), 0, v(1), v(2), v(3), 0), curve(v(4), 0, v(5), -v(2), v(6), 0); break;
                case 35: curve(v(0), v(1), v(2), v(3), v(4), v(5)), curve(v(6), v(7), v(8), v(9), v(10), v(11)); break;
                case 36: curve(v(0), v(1), v(2), v(3), v(4), 0), curve(v(5), 0, v(6), v(7), v(8), -(v(1) + v(3) + v(7))); break;
                case 37: {
                    const float dx = v(0) + v(2) + v(4) + v(6) + v(8), dy = v(1) + v(3) + v(5) + v(7) + v(9);
                    const bool flat = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
                    curve(v(0), v(1), v(2), v(3), v(4), v(5)), curve(v(6), v(7), v(8), v(9), flat ? v(10) : -dx, flat ? -dy : v(10));
                    break;
                }
                default: break;
                }
                break;
            default: break;
            }
            stack.clear();
        }
    };
    run(run, start, 0);
}

}  // namespace companion
