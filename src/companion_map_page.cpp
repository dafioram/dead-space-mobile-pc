#include "companion_map_page.h"

#include <algorithm>
#include <cmath>

namespace companion {
namespace {

using namespace colors;

constexpr float kPi = 3.14159265f;
constexpr float kOtherFloor = 0.38f;  // opacity of what is on another floor

Vec turned(Vec at, Vec forward, float along, float right) {
    return {at.x + forward.x * along - forward.y * right, at.y + forward.y * along + forward.x * right};
}

void ring(Canvas& c, Vec at, float radius, float width, Color color, bool dashed) {
    if (!dashed) return c.arc(at, radius, width, 0, 360, color);
    for (int i = 0; i < 9; ++i) c.arc(at, radius, width, float(i) * 40, float(i) * 40 + 24, color);
}

std::vector<Vec> regular(Vec at, float radius, int corners, float first_deg) {
    std::vector<Vec> out;
    for (int i = 0; i < corners; ++i) {
        const float a = (first_deg + 360.0f * float(i) / float(corners)) * kPi / 180.0f;
        out.push_back({at.x + radius * std::cos(a), at.y + radius * std::sin(a)});
    }
    return out;
}

void arrow(Canvas& c, Vec at, Vec forward, float size, Color color) {
    const Vec tip = turned(at, forward, size, 0), notch = turned(at, forward, -size * 0.4f, 0);
    for (const float side : {-1.0f, 1.0f}) c.polygon({tip, notch, turned(at, forward, -size * 0.8f, side * size * 0.8f)}, color);
}

void enemy(Canvas& c, EnemyKind kind, Vec at, Vec forward, float m, float opacity, bool glow = true) {
    const Color color = (kind == EnemyKind::exploder ? kAmber : kRed).faded(opacity);
    const bool large = kind == EnemyKind::brute || kind == EnemyKind::boss;
    if (glow) c.glow(regular(at, 6 * m, 12, 0), (large ? 40 : 24) * m, color.faded(0.45f));
    switch (kind) {
    case EnemyKind::slasher: arrow(c, at, forward, 17 * m, color); break;
    case EnemyKind::lurker: c.outline(regular(at, 15 * m, 4, 0), 5 * m, color); break;
    case EnemyKind::exploder:
        c.polygon(regular(at, 9 * m, 16, 0), color);
        ring(c, at, 16 * m, 3 * m, color, false);
        break;
    case EnemyKind::pregnant: c.polygon(regular(at, 17 * m, 5, -90), color); break;
    case EnemyKind::swarm:
        for (const Vec& p : regular(at, 8 * m, 3, -90)) c.polygon(regular(p, 4.5f * m, 8, 0), color);
        break;
    case EnemyKind::brute:
    case EnemyKind::boss: {
        const float size = (kind == EnemyKind::boss ? 34.0f : 25.0f) * m;
        c.polygon(regular(at, size, 6, -90), color);
        c.outline({turned(at, forward, 0, -size * 0.4f), turned(at, forward, size * 0.35f, 0), turned(at, forward, 0, size * 0.4f)},
                  5 * m, kInk, false);
        break;
    }
    }
}

void tag(Canvas& c, Vec at, const char* text, float m, float opacity, Color back = kText) {
    const float size = 21 * m, w = c.text_width(size, text) + 14 * m, h = 28 * m;
    c.rect(at.x - w * 0.5f, at.y - h * 0.5f, w, h, back.faded(opacity));
    c.text(at.x, at.y + size * 0.36f, size, text, kInk, Align::center);
}

bool is_tag(MarkKind kind) {
    return kind == MarkKind::bench || kind == MarkKind::store || kind == MarkKind::oxygen || kind == MarkKind::node_lock;
}

void battery(Canvas& c, Vec at, float m, float opacity) {
    const Color color = kAmber.faded(opacity);
    c.glow(regular(at, 10 * m, 12, 0), 22 * m, color.faded(0.4f));
    c.rect(at.x - 10 * m, at.y - 14 * m, 20 * m, 30 * m, color);
    c.rect(at.x - 5 * m, at.y - 19 * m, 10 * m, 5 * m, color);
    c.outline({{at.x + 3 * m, at.y - 9 * m}, {at.x - 4 * m, at.y + 2 * m}, {at.x + 4 * m, at.y + 1 * m}, {at.x - 3 * m, at.y + 11 * m}},
              3 * m, kInk, false);
}

void mark(Canvas& c, MarkKind kind, Vec at, float m, float opacity) {
    switch (kind) {
    case MarkKind::items: c.polygon(regular(at, 11 * m, 4, 0), kText.faded(opacity)); break;
    case MarkKind::battery: battery(c, at, m, opacity); break;
    case MarkKind::bench: tag(c, at, "Bench", m, opacity); break;
    case MarkKind::store: tag(c, at, "Store", m, opacity); break;
    case MarkKind::oxygen: tag(c, at, "O2", m, opacity); break;
    case MarkKind::node_lock: tag(c, at, "Node", m, opacity, kAmber); break;
    case MarkKind::spawn_point: ring(c, at, 13 * m, 2.5f * m, kDim.faded(0.6f * opacity), true); break;
    case MarkKind::lift:
        for (const float side : {-1.0f, 1.0f}) {
            c.polygon({{at.x, at.y + side * 19 * m}, {at.x - 13 * m, at.y + side * 5 * m}, {at.x + 13 * m, at.y + side * 5 * m}},
                      kText.faded(opacity));
        }
        break;
    }
}

void dashes(Canvas& c, const std::vector<Vec>& points, float width, float dash, float gap, Color color) {
    float along = 0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const Vec a = points[i - 1], b = points[i];
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        if (length <= 0) continue;
        const auto at = [&](float d) { return Vec{a.x + (b.x - a.x) * d / length, a.y + (b.y - a.y) * d / length}; };
        for (float d = -std::fmod(along, dash + gap); d < length; d += dash + gap) {
            const float from = std::max(0.0f, d), to = std::min(length, d + dash);
            if (to > from) c.line(at(from), at(to), width, color);
        }
        along += length;
    }
}

// The floor, one flat colour for each kind of place. The outline is drawn first and twice as wide, so that the
// floor covers its inner half, and all of it where two parts of the level meet.
void draw_floor(Canvas& c, const FloorPlan& floor, const MapView& view, float feet, bool all_seen, float line_width) {
    constexpr int kFloors = 3;  // this one, partly up or down, another one
    struct Look {
        Color fill, line;
    };
    constexpr Look unseen[kFloors] = {{{7, 20, 28}, {24, 58, 74}}, {{6, 17, 24}, {19, 46, 59}}, {{5, 14, 20}, {14, 34, 44}}};
    constexpr Look seen[kFloors] = {{{13, 45, 62}, {108, 195, 226}}, {{10, 33, 46}, {66, 124, 147}}, {{9, 28, 39}, {46, 91, 111}}};
    std::vector<Vec> fills[kFloors][2], lines[kFloors][2];
    const auto floor_of = [&](float y) {
        const float d = std::fabs(y - feet);
        return d < 1.6f ? 0 : d < 2.6f ? 1 : 2;
    };
    const Vec corner = c.to_window({0, 0}), unit = c.to_window({1, 1});
    const float zoom = std::max(0.001f, unit.x - corner.x);
    const float margin = 4 * view.scale;  // no piece is larger than 3 m
    const float left = -corner.x / zoom - margin, right = left + c.width() / zoom + 2 * margin;
    const float top = -corner.y / zoom - margin, bottom = top + c.height() / zoom + 2 * margin;
    const auto place = [&](Point3 p) {
        const auto [x, y] = view.place(p);
        return Vec{x, y};
    };
    const auto visible = [&](Vec p) { return p.x > left && p.x < right && p.y > top && p.y < bottom; };
    for (const FloorPlan::Piece& piece : floor.pieces()) {
        if (!visible(place(piece.middle))) continue;
        auto& out = fills[floor_of(piece.middle.y)][all_seen || piece.seen];
        for (const Point3& p : piece.corners) out.push_back(place(p));
    }
    for (const FloorPlan::Edge& edge : floor.edges()) {
        const Vec a = place(edge.a), b = place(edge.b);
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        if (!visible(a) || length < 0.01f) continue;
        auto& out = lines[floor_of((edge.a.y + edge.b.y) * 0.5f)][all_seen || edge.seen];
        const float x = (b.x - a.x) / length * line_width, y = (b.y - a.y) / length * line_width, e = 0.7f;
        const Vec p{a.x - y - x * e, a.y + x - y * e}, q{b.x - y + x * e, b.y + x + y * e}, r{b.x + y + x * e, b.y - x + y * e},
            s{a.x + y - x * e, a.y - x - y * e};
        for (const Vec& v : {p, q, r, p, r, s}) out.push_back(v);
    }
    for (int i = kFloors - 1; i >= 0; --i) {
        c.fill(lines[i][0], unseen[i].line);
        c.fill(lines[i][1], seen[i].line);
        c.fill(fills[i][0], unseen[i].fill);
        c.fill(fills[i][1], seen[i].fill);
    }
}

}  // namespace

void draw_map(Canvas& c, const State& s, const MapOptions& options, const MapArea& area, float m) {
    const MapState& map = s.map;
    const FloorPlan& floor = *map.floor;
    const bool survival = s.survival.active;
    const bool all_seen = survival || map.room;
    const int zoom = std::clamp(options.zoom(s), 0, int(kZoomScales.size()) - 1);
    MapView view;
    view.middle_x = area.x + area.w * 0.5f, view.middle_y = area.y + area.h * 0.5f;
    view.center = map.player;
    if (zoom == 0) {
        view.scale = fit_scale(floor, area.w - 60 * m, area.h - 60 * m);
        const Point3 low = floor.low(), high = floor.high();
        view.center = {(low.x + high.x) * 0.5f, 0, (low.z + high.z) * 0.5f};
    } else {
        view.scale = kZoomScales[std::size_t(zoom)] * std::min(1.0f, m * 1.25f);  // small windows show about as much
        if (options.turns(s)) {
            view.face_up(map.facing_x, map.facing_z);
            view.middle_y = area.y + area.h * 0.68f;  // more of what lies ahead
        }
    }
    const auto place = [&](Point3 p) {
        const auto [x, y] = view.place(p);
        return Vec{x, y};
    };
    const auto heading = [&](float x, float z) {
        const float length = std::hypot(x, z);
        if (length < 0.01f) return Vec{0, -1};
        const auto [dx, dy] = view.direction(x / length, z / length);
        return Vec{dx, dy};
    };
    const float feet = map.player.y - kPlayerHeight;
    // Objects stand on their floor or hang up to two metres above it.
    const auto opacity = [&](float y) { return y > feet - 1.8f && y < feet + 2.8f ? 1.0f : kOtherFloor; };

    draw_floor(c, floor, view, feet, all_seen, 2.8f * m);
    for (const DoorMark& door : map.doors) {
        const Point3 middle{(door.line.a.x + door.line.b.x) * 0.5f, door.line.a.y, (door.line.a.z + door.line.b.z) * 0.5f};
        const Vec a = place(door.line.a), b = place(door.line.b);
        const bool known = all_seen || floor.seen_near(middle);
        const Color color = (door.locked ? kRed : known ? kBright : kDim).faded(opacity(middle.y) * (known || door.locked ? 1.0f : 0.6f));
        if (!door.open) {
            c.line(a, b, 6 * m, color);
        } else {  // only the sides of the doorway
            const auto part = [&](float t) { return Vec{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; };
            c.line(a, part(0.2f), 6 * m, color);
            c.line(part(0.8f), b, 6 * m, color);
        }
    }
    if (map.route.size() > 1) {
        std::vector<Vec> points;
        for (const Point3& p : map.route) points.push_back(place(p));
        for (std::size_t i = 1; i < points.size(); ++i) c.line(points[i - 1], points[i], 16 * m, kBlue.faded(0.16f));
        dashes(c, points, 5 * m, 15 * m, 9 * m, kText);
    }

    // Lockers stand in rows: one symbol for those that would overlap.
    std::vector<std::pair<MarkKind, Vec>> drawn;
    for (const Mark& one : map.marks) {
        if (one.kind == MarkKind::spawn_point && !survival) continue;
        Vec at = place(one.at);
        const auto overlaps = [&](const auto& other) {
            return other.first == one.kind && std::hypot(other.second.x - at.x, other.second.y - at.y) < 20 * m;
        };
        if (std::any_of(drawn.begin(), drawn.end(), overlaps)) continue;
        if (is_tag(one.kind)) {  // Store and Bench are often side by side
            const auto covers = [&](const auto& other) {
                return is_tag(other.first) && std::fabs(other.second.x - at.x) < 64 * m && std::fabs(other.second.y - at.y) < 29 * m;
            };
            for (int i = 0; i < 4 && std::any_of(drawn.begin(), drawn.end(), covers); ++i) at.y += 30 * m;
        }
        drawn.push_back({one.kind, at});
        mark(c, one.kind, at, m, opacity(one.at.y));
    }
    if (map.has_target && !map.target_hidden) {
        // Beyond the edge: an arrow where the way there leaves the page.
        std::vector<Vec> way = {place(map.player), place(map.target)};
        if (map.route.size() > 1) {
            way.clear();
            for (const Point3& p : map.route) way.push_back(place(p));
        }
        const float inset = 22 * m, left = area.x + inset, right = area.x + area.w - inset, top = area.y + inset,
                    bottom = area.y + area.h - inset;
        const auto inside = [&](Vec p) { return p.x >= left && p.x <= right && p.y >= top && p.y <= bottom; };
        const Vec target = place(map.target);
        std::size_t leaving = 1;
        while (leaving + 1 < way.size() && inside(way[leaving])) ++leaving;
        const Vec a = way[leaving - 1], b = way[leaving];
        if (inside(target)) {
            c.glow(regular(target, 8 * m, 12, 0), 34 * m, kAmber.faded(0.45f));
            c.outline(regular(target, 21 * m, 4, 0), 4 * m, kAmber);
            c.polygon(regular(target, 11 * m, 4, 0), kAmber);
        } else if (const float length = std::hypot(b.x - a.x, b.y - a.y); length > 0.01f) {
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float to_side = dx > 0 ? (right - a.x) / dx : dx < 0 ? (left - a.x) / dx : 1.0f;
            const float to_end = dy > 0 ? (bottom - a.y) / dy : dy < 0 ? (top - a.y) / dy : 1.0f;
            const float share = std::clamp(std::min(to_side, to_end), 0.0f, 1.0f);
            const Vec at{std::clamp(a.x + dx * share, left, right), std::clamp(a.y + dy * share, top, bottom)};
            c.glow(regular(at, 6 * m, 12, 0), 30 * m, kAmber.faded(0.4f));
            arrow(c, at, {dx / length, dy / length}, 20 * m, kAmber);
        }
    }
    if (survival || options.story_enemies) {
        for (const EnemyMark& one : map.enemies) enemy(c, one.kind, place(one.at), heading(one.facing_x, one.facing_z), m, opacity(one.at.y));
    }

    const Vec at = place(map.player), forward = heading(map.facing_x, map.facing_z);
    // In a room seen from the side, the player can also face straight at the viewer or away.
    const bool sideways = std::hypot(map.facing_x, map.facing_z) > 0.3f;
    if (sideways) {
        std::vector<Vec> rim;
        for (int i = -6; i <= 6; ++i) {
            const float a = float(i) * 4.0f * kPi / 180.0f;
            rim.push_back(turned(at, forward, 170 * m * std::cos(a), 170 * m * std::sin(a)));
        }
        c.fan(at, rim, kText.faded(0.42f), kText.faded(0.0f));
    }
    c.glow(regular(at, 8 * m, 12, 0), 30 * m, kBlue.faded(0.5f));
    if (sideways) arrow(c, at, forward, 20 * m, kBright);
    else c.polygon(regular(at, 12 * m, 20, 0), kBright);
}

void draw_legend(Canvas& c, float x, float y, float width, float size) {
    struct Entry {
        const char* name;
        int enemy;  // -1: a mark
        MarkKind mark;
    };
    const Entry entries[] = {{"Slasher", int(EnemyKind::slasher), {}},   {"Exploder", int(EnemyKind::exploder), {}},
                             {"Lurker", int(EnemyKind::lurker), {}},     {"Pregnant", int(EnemyKind::pregnant), {}},
                             {"Swarm", int(EnemyKind::swarm), {}},       {"Brute", int(EnemyKind::brute), {}},
                             {"Spawn point", -1, MarkKind::spawn_point}, {"Items", -1, MarkKind::items}};
    float used = 0;
    for (const Entry& e : entries) used += c.text_width(size, e.name) + 40;
    const float gap = std::max(12.0f, (width - used) / float(std::size(entries) - 1));
    for (const Entry& e : entries) {
        const Vec at{x + 14, y - size * 0.36f};
        if (e.enemy >= 0) enemy(c, EnemyKind(e.enemy), at, {0, -1}, e.enemy == int(EnemyKind::brute) ? 0.62f : 0.8f, 1.0f, false);
        else mark(c, e.mark, at, 0.9f, 1.0f);
        c.text(x + 40, y, size, e.name, kText);
        x += c.text_width(size, e.name) + 40 + gap;
    }
}

}  // namespace companion
