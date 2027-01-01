#include "companion_font.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace companion {
namespace {

constexpr int kCurveSteps = 8;
constexpr int kMaxCompositeDepth = 4;
constexpr int kMaxBitmapSide = 2048;

// Adds one edge to a signed-area accumulation buffer: a running sum over each row then gives exact coverage.
void accumulate(std::vector<float>& acc, int w, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float dir = 1.0f;
    if (y0 > y1) {
        std::swap(x0, x1);
        std::swap(y0, y1);
        dir = -1.0f;
    }
    const float dxdy = (x1 - x0) / (y1 - y0);
    float x = x0;
    for (int row = std::max(0, int(y0)); row < std::min(h, int(std::ceil(y1))); ++row) {
        const float dy = std::min(float(row + 1), y1) - std::max(float(row), y0);
        if (dy <= 0.0f) continue;
        const float next = x + dxdy * dy;
        const float d = dy * dir;
        const float left = std::clamp(std::min(x, next), 0.0f, float(w)), right = std::clamp(std::max(x, next), 0.0f, float(w));
        float* const line = &acc[std::size_t(row) * std::size_t(w + 2)];
        const int first = int(left), last = int(std::ceil(right));
        if (last <= first + 1) {
            const float mid = 0.5f * (left + right) - float(first);
            line[first] += d * (1.0f - mid);
            line[first + 1] += d * mid;
        } else {
            const float s = 1.0f / (right - left), a = 1.0f - (left - float(first));
            const float covered_first = 0.5f * s * a * a;
            const float tail = right - float(last) + 1.0f, covered_last = 0.5f * s * tail * tail;
            line[first] += d * covered_first;
            if (last == first + 2) {
                line[first + 1] += d * (1.0f - covered_first - covered_last);
            } else {
                const float second = s * (a + 0.5f);
                line[first + 1] += d * (second - covered_first);
                for (int i = first + 2; i < last - 1; ++i) line[i] += d * s;
                line[last - 1] += d * (1.0f - (second + float(last - first - 3) * s) - covered_last);
            }
            line[last] += d * covered_last;
        }
        x = next;
    }
}

}  // namespace

Font::Table Font::table(const char* tag) const {
    const int n = u16(4);
    for (int i = 0; i < n; ++i) {
        const std::size_t at = 12 + 16 * std::size_t(i);
        if (at + 16 > data_.size()) break;
        if (std::memcmp(&data_[at], tag, 4) != 0) continue;
        const Table t{u32(at + 8), u32(at + 12)};
        if (t.offset <= data_.size() && t.size <= data_.size() - t.offset) return t;
    }
    return {};
}

bool Font::load(std::vector<std::uint8_t> file) {
    *this = {};
    data_ = std::move(file);
    const Table head = table("head"), maxp = table("maxp"), hhea = table("hhea"), cmap = table("cmap");
    glyf_ = table("glyf");
    loca_ = table("loca");
    hmtx_ = table("hmtx");
    if (head.size < 54 || maxp.size < 6 || hhea.size < 36 || !hmtx_.size) return false;
    if (const Table cff = table("CFF "); cff.size) {
        if (!load_cff(cff)) return false;
    } else if (!glyf_.size || !loca_.size) {
        return false;
    }
    for (int i = 0; i < u16(cmap.offset + 2) && !cmap_; ++i) {
        const std::size_t record = cmap.offset + 4 + 8 * std::size_t(i), sub = cmap.offset + u32(record + 4);
        const int platform = u16(record), encoding = u16(record + 2);
        if ((platform == 0 || (platform == 3 && encoding == 1)) && u16(sub) == 4) cmap_ = sub;
    }
    if (!cmap_) return false;
    glyph_count_ = u16(maxp.offset + 4);
    metric_count_ = u16(hhea.offset + 34);
    long_loca_ = s16(head.offset + 50) != 0;
    units_per_em_ = metric_count_ > 0 ? u16(head.offset + 18) : 0;
    return loaded();
}

int Font::glyph_index(char32_t c) const {
    if (!cmap_ || c > 0xffff) return 0;
    const std::size_t segments = u16(cmap_ + 6) / 2, ends = cmap_ + 14, starts = ends + 2 * segments + 2;
    for (std::size_t i = 0; i < segments; ++i) {
        if (c > u16(ends + 2 * i)) continue;
        const unsigned start = u16(starts + 2 * i);
        if (c < start) return 0;
        const std::size_t range_at = starts + 4 * segments + 2 * i;
        const unsigned delta = u16(starts + 2 * segments + 2 * i), range = u16(range_at);
        unsigned glyph = unsigned(c);
        if (range) glyph = u16(range_at + range + 2 * (unsigned(c) - start));
        if (range && !glyph) return 0;
        glyph = (glyph + delta) & 0xffffu;
        return int(glyph) < glyph_count_ ? int(glyph) : 0;
    }
    return 0;
}

float Font::advance(char32_t c, float em_px) const {
    if (!loaded()) return 0.0f;
    const int glyph = std::min(glyph_index(c), metric_count_ - 1);
    return float(u16(hmtx_.offset + 4 * std::size_t(glyph))) * em_px / float(units_per_em_);
}

void Font::outline(int glyph, float scale, int depth, std::vector<Segment>& out) const {
    if (glyph < 0 || glyph >= glyph_count_ || depth > kMaxCompositeDepth) return;
    const auto location = [&](int g) {
        return long_loca_ ? std::size_t(u32(loca_.offset + 4 * std::size_t(g)))
                          : 2 * std::size_t(u16(loca_.offset + 2 * std::size_t(g)));
    };
    const std::size_t begin = location(glyph), end = location(glyph + 1);
    if (end <= begin || end > glyf_.size) return;
    std::size_t at = glyf_.offset + begin;
    const int contours = s16(at);
    at += 10;
    if (contours < 0) {
        for (bool more = true; more && at + 4 <= data_.size();) {
            const unsigned flags = u16(at);
            const int part = u16(at + 2);
            at += 4;
            const bool words = flags & 1u;
            const float dx = words ? float(s16(at)) : float(std::int8_t(u8(at)));
            const float dy = words ? float(s16(at + 2)) : float(std::int8_t(u8(at + 1)));
            at += words ? 4 : 2;
            float m[4] = {1, 0, 0, 1};
            const auto f2dot14 = [&] { at += 2; return float(s16(at - 2)) / 16384.0f; };
            if (flags & 0x08u) m[0] = m[3] = f2dot14();
            else if (flags & 0x40u) m[0] = f2dot14(), m[3] = f2dot14();
            else if (flags & 0x80u) for (float& v : m) v = f2dot14();
            std::vector<Segment> parts;
            outline(part, scale, depth + 1, parts);
            const bool offsets = flags & 2u;  // otherwise they are point numbers, which nothing we use needs
            for (Segment& s : parts) {
                for (Point& p : s) {
                    p = {p.x * m[0] + p.y * m[2] + (offsets ? dx * scale : 0), p.x * m[1] + p.y * m[3] + (offsets ? dy * scale : 0)};
                }
                out.push_back(std::move(s));
            }
            more = flags & 0x20u;
        }
        return;
    }
    std::vector<int> ends;
    for (int i = 0; i < contours; ++i, at += 2) ends.push_back(u16(at));
    const int count = ends.empty() ? 0 : ends.back() + 1;
    if (count <= 0 || std::size_t(count) > data_.size()) return;
    at += 2 + u16(at);  // hinting instructions
    std::vector<std::uint8_t> flags;
    while (int(flags.size()) < count && at < data_.size()) {
        const std::uint8_t f = u8(at++);
        flags.insert(flags.end(), 1 + std::size_t(f & 8 ? u8(at++) : 0), f);
    }
    if (int(flags.size()) < count) return;
    std::vector<Point> points(static_cast<std::size_t>(count));
    for (int axis = 0; axis < 2; ++axis) {
        const int short_bit = axis ? 4 : 2, same_bit = axis ? 32 : 16;
        int v = 0;
        for (int i = 0; i < count; ++i) {
            const int f = flags[std::size_t(i)];
            if (f & short_bit) v += f & same_bit ? u8(at++) : -int(u8(at++));
            else if (!(f & same_bit)) v += s16(at), at += 2;
            (axis ? points[std::size_t(i)].y : points[std::size_t(i)].x) = float(v) * scale;
        }
    }
    const auto middle = [](Point a, Point b) { return Point{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f}; };
    for (int c = 0, first = 0; c < contours; first = ends[std::size_t(c)] + 1, ++c) {
        const int n = ends[std::size_t(c)] - first + 1;
        if (n < 2 || first + n > count) continue;
        const auto point = [&](int i) { return points[std::size_t(first + i % n)]; };
        const auto on = [&](int i) { return (flags[std::size_t(first + i % n)] & 1) != 0; };
        int begin_at = 0;
        while (begin_at < n && !on(begin_at)) ++begin_at;
        const bool none_on = begin_at == n;
        if (none_on) begin_at = 0;
        Segment s;
        Point pen = none_on ? middle(point(n - 1), point(0)) : point(begin_at);
        s.push_back(pen);
        for (int k = none_on ? 0 : 1; k < n + (none_on ? 0 : 1); ++k) {
            const int i = begin_at + k;
            if (on(i)) {
                s.push_back(pen = point(i));
                continue;
            }
            const Point control = point(i), target = on(i + 1) ? point(i + 1) : middle(control, point(i + 1));
            for (int step = 1; step <= kCurveSteps; ++step) {
                const float t = float(step) / kCurveSteps, u = 1.0f - t;
                s.push_back({u * u * pen.x + 2 * u * t * control.x + t * t * target.x,
                             u * u * pen.y + 2 * u * t * control.y + t * t * target.y});
            }
            pen = target;
            if (on(i + 1)) ++k;
        }
        out.push_back(std::move(s));
    }
}

GlyphBitmap Font::render(char32_t c, float em_px) const {
    GlyphBitmap bitmap;
    if (!loaded() || em_px <= 0.0f) return bitmap;
    std::vector<Segment> contours;
    if (cff_) outline_cff(glyph_index(c), em_px / float(units_per_em_), contours);
    else outline(glyph_index(c), em_px / float(units_per_em_), 0, contours);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const Segment& s : contours) {
        for (const Point& p : s) {
            x0 = std::min(x0, p.x), x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
        }
    }
    if (x1 < x0) return bitmap;  // a space
    bitmap.left = int(std::floor(x0));
    bitmap.top = int(std::ceil(y1));
    bitmap.w = int(std::ceil(x1)) - bitmap.left;
    bitmap.h = bitmap.top - int(std::floor(y0));
    if (bitmap.w <= 0 || bitmap.h <= 0 || bitmap.w > kMaxBitmapSide || bitmap.h > kMaxBitmapSide) return {};
    std::vector<float> acc(std::size_t(bitmap.w + 2) * std::size_t(bitmap.h));
    for (const Segment& s : contours) {
        for (std::size_t i = 0; i < s.size(); ++i) {
            const Point& a = s[i];
            const Point& b = s[(i + 1) % s.size()];
            accumulate(acc, bitmap.w, bitmap.h, a.x - float(bitmap.left), float(bitmap.top) - a.y,
                       b.x - float(bitmap.left), float(bitmap.top) - b.y);
        }
    }
    bitmap.alpha.resize(std::size_t(bitmap.w) * std::size_t(bitmap.h));
    for (int y = 0; y < bitmap.h; ++y) {
        float sum = 0.0f;
        for (int x = 0; x < bitmap.w; ++x) {
            sum += acc[std::size_t(y) * std::size_t(bitmap.w + 2) + std::size_t(x)];
            bitmap.alpha[std::size_t(y) * std::size_t(bitmap.w) + std::size_t(x)] =
                std::uint8_t(std::lround(std::min(1.0f, std::fabs(sum)) * 255.0f));
        }
    }
    return bitmap;
}

}  // namespace companion
