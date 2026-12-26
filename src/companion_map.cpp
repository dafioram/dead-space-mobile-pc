#include "companion_map.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <string_view>
#include <tuple>

namespace companion {
namespace {

constexpr float kCell = 0.5f;
constexpr float kSampleStep = 0.25f;     // finer than a cell, so that none is missed
constexpr float kMaxPieceSide = 2.0f;    // smaller pieces: what was seen has a finer outline
constexpr float kMinPieceArea = 0.0005f;  // from above; drops vertical faces
constexpr float kStep = 0.8f;            // height difference between two samples: stairs and ramps
constexpr float kSightRange = 14.0f;
constexpr float kNearbyRange = 5.0f;  // seen without a floor below the player (Zero-G)
constexpr float kSameFloor = 2.5f;
constexpr float kNearPiece = 2.0f;
constexpr float kLinkRange = 25.0f;
constexpr float kWallCost = 3.0f;
constexpr float kJoinRange = 12.0f, kJoinHeight = 4.0f;  // from an end of the route to a node it does not lead straight to
constexpr float kRoomDepth = 1.0f / 15.0f, kBandWidth = 1.4f;
constexpr float kLiftReach = 10.0f, kLiftShaft = 3.0f;

float flat_distance(Point3 a, Point3 b) { return std::hypot(b.x - a.x, b.z - a.z); }
float distance(Point3 a, Point3 b) { return std::hypot(b.x - a.x, b.y - a.y, b.z - a.z); }
Point3 between(Point3 a, Point3 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
float area_from_above(const Triangle& t) {
    return std::fabs((t[1].x - t[0].x) * (t[2].z - t[0].z) - (t[2].x - t[0].x) * (t[1].z - t[0].z)) * 0.5f;
}

std::uint64_t cell_key(float x, float z, float size = kCell) {
    const auto part = [size](float v) { return std::uint32_t(std::int32_t(std::floor(v / size))); };
    return (std::uint64_t(part(x)) << 32) | part(z);
}

// Same corner in neighbouring triangles: within a few centimetres.
using CornerKey = std::array<std::int32_t, 3>;
CornerKey corner_key(Point3 p) {
    const auto part = [](float v) { return std::int32_t(std::lround(v * 20.0f)); };
    return {part(p.x), part(p.y), part(p.z)};
}
struct EdgeHash {
    std::size_t operator()(const std::pair<CornerKey, CornerKey>& e) const {
        std::size_t h = 1469598103934665603u;
        for (const CornerKey& k : {e.first, e.second}) {
            for (const std::int32_t v : k) h = (h ^ std::size_t(std::uint32_t(v))) * 1099511628211u;
        }
        return h;
    }
};

void split(const Triangle& t, std::vector<FloorPlan::Piece>& out) {
    std::size_t longest = 0;
    float length = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const float side = distance(t[i], t[(i + 1) % 3]);
        if (side > length) length = side, longest = i;
    }
    if (length <= kMaxPieceSide) {
        out.push_back({t, {(t[0].x + t[1].x + t[2].x) / 3, (t[0].y + t[1].y + t[2].y) / 3, (t[0].z + t[1].z + t[2].z) / 3}});
        return;
    }
    const Point3 a = t[longest], b = t[(longest + 1) % 3], c = t[(longest + 2) % 3], middle = between(a, b, 0.5f);
    split({a, middle, c}, out);
    split({middle, b, c}, out);
}

bool crosses(Point3 a, Point3 b, const Barrier& door) {
    if (std::fabs((a.y + b.y) * 0.5f - (door.a.y + door.b.y) * 0.5f) > kSameFloor) return false;
    const auto side = [](Point3 p, Point3 q, Point3 r) { return (q.x - p.x) * (r.z - p.z) - (q.z - p.z) * (r.x - p.x); };
    return side(a, b, door.a) * side(a, b, door.b) < 0 && side(door.a, door.b, a) * side(door.a, door.b, b) < 0;
}

}  // namespace

FloorPlan::FloorPlan(const std::vector<Triangle>& floor, bool all_edges) {
    constexpr float kHuge = std::numeric_limits<float>::max();
    low_ = {kHuge, kHuge, kHuge};
    high_ = {-kHuge, -kHuge, -kHuge};
    struct Side {
        Point3 a, b;
        int count = 0;
    };
    std::unordered_map<std::pair<CornerKey, CornerKey>, Side, EdgeHash> sides;
    for (const Triangle& t : floor) {
        if (!(area_from_above(t) > kMinPieceArea)) continue;
        split(t, pieces_);
        add_cells(t);
        for (std::size_t i = 0; i < 3; ++i) {
            const Point3 a = t[i], b = t[(i + 1) % 3];
            low_ = {std::min(low_.x, a.x), std::min(low_.y, a.y), std::min(low_.z, a.z)};
            high_ = {std::max(high_.x, a.x), std::max(high_.y, a.y), std::max(high_.z, a.z)};
            const CornerKey ka = corner_key(a), kb = corner_key(b);
            Side& side = sides[ka < kb ? std::pair{ka, kb} : std::pair{kb, ka}];
            side = {a, b, side.count + 1};
        }
    }
    if (pieces_.empty()) low_ = high_ = {};
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        areas_[cell_key(pieces_[i].middle.x, pieces_[i].middle.z, kNearPiece)].push_back(std::uint32_t(i));
    }
    for (const auto& [key, side] : sides) {
        if (side.count != 1 && !all_edges) continue;
        const int parts = std::max(1, int(std::ceil(distance(side.a, side.b) / kMaxPieceSide)));
        for (int i = 0; i < parts; ++i) {
            edges_.push_back({between(side.a, side.b, float(i) / float(parts)), between(side.a, side.b, float(i + 1) / float(parts))});
        }
    }
    // The map above has no fixed order; keep_seen() needs one.
    std::sort(edges_.begin(), edges_.end(), [](const Edge& p, const Edge& q) {
        return std::tie(p.a.x, p.a.z, p.a.y, p.b.x, p.b.z, p.b.y) < std::tie(q.a.x, q.a.z, q.a.y, q.b.x, q.b.z, q.b.y);
    });
}

void FloorPlan::add_cells(const Triangle& t) {
    const int n = std::max(1, int(std::ceil(std::max({distance(t[0], t[1]), distance(t[1], t[2]), distance(t[2], t[0])}) / kSampleStep)));
    for (int i = 0; i <= n; ++i) {
        for (int j = 0; j <= n - i; ++j) {
            const float u = float(i) / float(n), v = float(j) / float(n), w = 1 - u - v;
            const float x = t[0].x * w + t[1].x * u + t[2].x * v, y = t[0].y * w + t[1].y * u + t[2].y * v,
                        z = t[0].z * w + t[1].z * u + t[2].z * v;
            auto& heights = cells_[cell_key(x, z)];
            if (std::none_of(heights.begin(), heights.end(), [&](float h) { return std::fabs(h - y) < 0.2f; })) heights.push_back(y);
        }
    }
}

bool FloorPlan::cell_height(float x, float z, float near, float tolerance, float& height) const {
    const auto cell = cells_.find(cell_key(x, z));
    if (cell == cells_.end()) return false;
    float best = tolerance;
    bool found = false;
    for (const float h : cell->second) {
        if (std::fabs(h - near) > best) continue;
        best = std::fabs(h - near), height = h, found = true;
    }
    return found;
}

bool FloorPlan::floor_below(Point3 p, float reach, float& height) const {
    return cell_height(p.x, p.z, p.y - reach * 0.5f + 0.1f, reach * 0.5f + 0.1f, height);
}

bool FloorPlan::clear(Point3 from, Point3 to, const std::vector<Barrier>& barriers) const {
    for (const Barrier& door : barriers) {
        if (crosses(from, to, door)) return false;
    }
    const int steps = int(std::ceil(flat_distance(from, to) / kCell));
    float height = from.y;
    bool gap = false;  // one missing sample is allowed: level parts do not always touch
    for (int i = 0; i <= steps; ++i) {
        const Point3 p = between(from, to, steps ? float(i) / float(steps) : 0.0f);
        const bool there = cell_height(p.x, p.z, height, kStep, height);
        if (!there && gap) return false;
        gap = !there;
    }
    return std::fabs(height - to.y) <= 1.2f;
}

void FloorPlan::look_around(Point3 player, const std::vector<Barrier>& barriers) {
    float floor = 0;
    const bool standing = floor_below(player, 2.0f, floor);
    const Point3 eye{player.x, floor, player.z};
    const auto sees = [&](Point3 p) {
        if (!standing) return distance(player, p) <= kNearbyRange;
        return std::fabs(p.y - floor) <= 5.0f && flat_distance(eye, p) <= kSightRange && clear(eye, p, barriers);
    };
    for (Piece& piece : pieces_) piece.seen = piece.seen || sees(piece.middle);
    for (Edge& edge : edges_) {
        if (edge.seen) continue;
        // From just inside: the outline itself lies on the wall.
        const Point3 middle = between(edge.a, edge.b, 0.5f);
        const float far = std::max(0.01f, flat_distance(eye, middle));
        edge.seen = sees(standing ? Point3{middle.x + (eye.x - middle.x) * std::min(1.0f, 0.3f / far), middle.y,
                                           middle.z + (eye.z - middle.z) * std::min(1.0f, 0.3f / far)}
                                  : middle);
    }
}

bool FloorPlan::seen_near(Point3 p) const {
    for (int i = 0; i < 9; ++i) {
        const auto area = areas_.find(cell_key(p.x + float(i % 3 - 1) * kNearPiece, p.z + float(i / 3 - 1) * kNearPiece, kNearPiece));
        if (area == areas_.end()) continue;
        for (const std::uint32_t at : area->second) {
            const Piece& piece = pieces_[at];
            if (piece.seen && std::fabs(piece.middle.y - p.y) <= kSameFloor && flat_distance(piece.middle, p) <= kNearPiece) return true;
        }
    }
    return false;
}

void FloorPlan::keep_seen(const FloorPlan& before) {
    if (pieces_.size() != before.pieces_.size() || edges_.size() != before.edges_.size() ||
        distance(low_, before.low_) > 0.01f || distance(high_, before.high_) > 0.01f) return;
    for (std::size_t i = 0; i < pieces_.size(); ++i) pieces_[i].seen = before.pieces_[i].seen;
    for (std::size_t i = 0; i < edges_.size(); ++i) edges_[i].seen = before.edges_[i].seen;
}

// ---------------------------------------------------------------- Zero-G rooms

namespace {

float dot(Point3 a, Point3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// The tanks in the sewers are rings around the way through, and the reactor's shaft is climbed down on its walls.
constexpr Point3 kDown{0, -1, 0};
constexpr RoomView kRooms[] = {
    {"03_water_02", {-55.6f, -13, -14}, {-31.4f, 15, 13}, {0, 0, 1}, kDown, {-1, 0, 0}},
    {"03_water_02", {-25.6f, -19, -155}, {-1.4f, 9, -129}, {0, 0, 1}, kDown, {-1, 0, 0}},
    {"06_titan_reactor_01", {-42, -10, -62}, {45, 262, 42}, {1, 0, 0}, kDown, {0, 0, 1}},
};

}  // namespace

Point3 RoomView::turn(Point3 d) const { return {dot(d, right), dot(d, toward) * kRoomDepth, dot(d, down)}; }
Point3 RoomView::place(Point3 p) const { return turn(p); }

const RoomView* find_room(const char* level, Point3 player) {
    for (const RoomView& room : kRooms) {
        if (std::string_view(level) == room.level && room.contains(player)) return &room;
    }
    return nullptr;
}

FloorPlan room_plan(const RoomView& view, const std::vector<Triangle>& floor) {
    std::vector<Triangle> out;
    for (const Triangle& t : floor) {
        if (!view.contains(t[0]) || !view.contains(t[1]) || !view.contains(t[2])) continue;
        const Point3 u{t[1].x - t[0].x, t[1].y - t[0].y, t[1].z - t[0].z}, v{t[2].x - t[0].x, t[2].y - t[0].y, t[2].z - t[0].z};
        const Point3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const float twice_area = std::sqrt(dot(n, n));
        if (twice_area < 0.01f) continue;
        const Triangle seen = {view.place(t[0]), view.place(t[1]), view.place(t[2])};
        if (area_from_above(seen) * 2 > twice_area * 0.2f) {
            out.push_back(seen);
            continue;
        }
        // Edge-on: its longest side, widened away from where one stands.
        std::size_t a = 0;
        for (std::size_t i = 1; i < 3; ++i) {
            if (flat_distance(seen[i], seen[(i + 1) % 3]) > flat_distance(seen[a], seen[(a + 1) % 3])) a = i;
        }
        Point3 back = view.turn({-n.x, -n.y, -n.z});
        const float length = std::hypot(back.x, back.z);
        if (length < 0.001f) continue;
        back = {back.x / length * kBandWidth, 0, back.z / length * kBandWidth};
        const Point3 p = seen[a], q = seen[(a + 1) % 3];
        const Point3 p2{p.x + back.x, p.y, p.z + back.z}, q2{q.x + back.x, q.y, q.z + back.z};
        out.push_back({p, q, q2});
        out.push_back({p, q2, p2});
    }
    return FloorPlan(out, true);
}

// ---------------------------------------------------------------- the way to the objective

void add_lifts(PathGraph& graph, const std::vector<Point3>& lift_stops) {
    const std::size_t walked = graph.nodes.size();
    graph.on_wall.resize(walked, false);
    for (const Point3& stop : lift_stops) {
        const std::size_t self = graph.nodes.size();
        std::size_t nearest = walked;
        float best = kLiftReach;
        for (std::size_t i = 0; i < walked; ++i) {
            if (std::fabs(graph.nodes[i].y - stop.y) > kSameFloor) continue;
            if (const float d = distance(graph.nodes[i], stop); d < best) best = d, nearest = i;
        }
        if (nearest < walked) graph.links.push_back({self, nearest});
        for (std::size_t i = walked; i < self; ++i) {
            if (flat_distance(graph.nodes[i], stop) <= kLiftShaft) graph.links.push_back({self, i});
        }
        graph.nodes.push_back(stop);
        graph.on_wall.push_back(false);
    }
}

void join_parts(PathGraph& graph, const FloorPlan& plan) {
    const std::size_t n = graph.nodes.size();
    std::vector<std::size_t> part(n);
    std::iota(part.begin(), part.end(), std::size_t(0));
    const auto part_of = [&](std::size_t i) {
        while (part[i] != i) i = part[i] = part[part[i]];
        return i;
    };
    for (const auto& [a, b] : graph.links) {
        if (a < n && b < n) part[part_of(a)] = part_of(b);
    }
    for (std::size_t i = 0; i < n; ++i) part[i] = part_of(i);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            if (part[i] == part[j] || distance(graph.nodes[i], graph.nodes[j]) > kLinkRange) continue;
            if (plan.clear(graph.nodes[i], graph.nodes[j], {})) graph.links.push_back({i, j});
        }
    }
}

std::vector<Point3> find_route(const PathGraph& graph, const FloorPlan& plan, Point3 player, Point3 target,
                               const std::vector<Barrier>& barriers) {
    // The floor below each end: objects sit at different heights.
    const auto grounded = [&](Point3 p) {
        float height = 0;
        if (plan.floor_below({p.x, p.y + 0.3f, p.z}, 3.0f, height)) p.y = height;
        return p;
    };
    const Point3 from = grounded(player), to = grounded(target);
    const std::vector<Barrier> open;  // a route may lead through closed doors
    if (plan.clear(from, to, barriers)) return {from, to};
    const std::size_t n = graph.nodes.size();
    if (!n) return {};
    constexpr float kNever = std::numeric_limits<float>::max();

    // How far each node is from an end, for those that lead straight to it. Otherwise only the nearest one, if it is
    // close by: the network does not reach everywhere, and then there is no route to show.
    const auto reach = [&](Point3 end, const std::vector<Barrier>& doors) {
        std::vector<float> out(n, kNever);
        std::size_t nearest = 0;
        float best = kNever;
        bool any = false;
        for (std::size_t i = 0; i < n; ++i) {
            const Point3 node = graph.nodes[i];
            // Prefer the same floor: the way through the ceiling is not short.
            const float d = distance(node, end) + 4 * std::max(0.0f, std::fabs(node.y - end.y) - 1.0f);
            if (d < best) best = d, nearest = i;
            if (flat_distance(node, end) > kLinkRange || !plan.clear(end, node, doors)) continue;
            out[i] = distance(node, end);
            any = true;
        }
        if (!any && flat_distance(graph.nodes[nearest], end) <= kJoinRange && std::fabs(graph.nodes[nearest].y - end.y) <= kJoinHeight) {
            out[nearest] = best;
        }
        return out;
    };
    std::vector<std::vector<std::pair<std::size_t, float>>> next(n);
    for (const auto& [a, b] : graph.links) {
        if (a >= n || b >= n || a == b) continue;
        const bool wall = (a < graph.on_wall.size() && graph.on_wall[a]) || (b < graph.on_wall.size() && graph.on_wall[b]);
        const float cost = distance(graph.nodes[a], graph.nodes[b]) * (wall ? kWallCost : 1.0f);
        next[a].push_back({b, cost});
        next[b].push_back({a, cost});
    }
    // From the target outwards, so that the first step can be chosen afterwards.
    std::vector<float> left = reach(to, open);
    std::vector<std::size_t> after(n, n);
    using Entry = std::pair<float, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    for (std::size_t i = 0; i < n; ++i) {
        if (left[i] < kNever) queue.push({left[i], i});
    }
    while (!queue.empty()) {
        const auto [d, i] = queue.top();
        queue.pop();
        if (d > left[i]) continue;
        for (const auto& [j, cost] : next[i]) {
            if (d + cost >= left[j]) continue;
            left[j] = d + cost, after[j] = i;
            queue.push({left[j], j});
        }
    }
    const std::vector<float> first = reach(from, barriers);
    std::size_t at = n;
    float best = kNever;
    for (std::size_t i = 0; i < n; ++i) {
        if (first[i] < kNever && left[i] < kNever && first[i] + left[i] < best) best = first[i] + left[i], at = i;
    }
    if (at == n) return {};
    std::vector<Point3> route = {from};
    for (; at < n; at = after[at]) route.push_back(graph.nodes[at]);
    route.push_back(to);
    return route;
}

float length_of(const std::vector<Point3>& route) {
    float sum = 0;
    for (std::size_t i = 1; i < route.size(); ++i) sum += distance(route[i - 1], route[i]);
    return sum;
}

bool lost_in_maze(const char* level, Point3 target, Point3 player) {
    constexpr float kEntranceX = -3, kEntranceZ = 20;  // the door; the maze lies towards larger z
    return std::string_view(level) == "04_food_01" && std::hypot(target.x - kEntranceX, target.z - kEntranceZ) < 1.5f &&
           player.z > kEntranceZ + 1;
}

// ---------------------------------------------------------------- on the page

void MapView::face_up(float x, float z) {
    const float length = std::hypot(x, z);
    if (length < 0.01f) return;
    right_x = -z / length, right_z = -x / length;
}

std::pair<float, float> MapView::direction(float x, float z) const {
    return {x * right_x - z * right_z, x * right_z + z * right_x};
}

std::pair<float, float> MapView::place(Point3 p) const {
    const auto [x, y] = direction(p.x - center.x, p.z - center.z);
    return {middle_x + x * scale, middle_y + y * scale};
}

float fit_scale(const FloorPlan& plan, float width, float height) {
    const float w = std::max(1.0f, plan.high().x - plan.low().x), h = std::max(1.0f, plan.high().z - plan.low().z);
    return std::clamp(std::min(width / w, height / h), 0.1f, kZoomScales.back());
}

int next_zoom(int level, int step, float whole_level_scale) {
    const int count = int(kZoomScales.size());
    for (int i = level + step; i > 0 && i < count; i += step) {
        if (kZoomScales[std::size_t(i)] > whole_level_scale * 1.05f) return i;
    }
    return step < 0 ? 0 : level;
}

int other_zoom(int level, int close, float whole_level_scale) {
    if (level > 0) return 0;
    const int before = std::max(0, close - 1), closer = next_zoom(before, 1, whole_level_scale);
    return closer == before ? 0 : closer;
}

}  // namespace companion
