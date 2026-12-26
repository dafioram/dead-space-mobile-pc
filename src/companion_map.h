// The companion window's map: the level's floor, what has been seen of it, and the way to the objective.
// No access to the game here, so that tests can cover it.
#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace companion {

// Metres, as in the game: y is up. Seen from above, x runs to the right and z towards the bottom.
struct Point3 {
    float x = 0, y = 0, z = 0;
};
using Triangle = std::array<Point3, 3>;

inline constexpr float kPlayerHeight = 1.0f;  // the game's player position is this far above the floor

// A closed door, from above. Nothing is seen through it.
struct Barrier {
    Point3 a, b;
};

class FloorPlan {
public:
    struct Piece {
        Triangle corners;
        Point3 middle;
        bool seen = false;
    };
    struct Edge {  // where the floor ends
        Point3 a, b;
        bool seen = false;
    };

    FloorPlan() = default;
    // `all_edges`: also those between two triangles. For triangles that cover each other in part, which then hide
    // the edges inside.
    explicit FloorPlan(const std::vector<Triangle>& floor, bool all_edges = false);

    const std::vector<Piece>& pieces() const { return pieces_; }
    const std::vector<Edge>& edges() const { return edges_; }
    Point3 low() const { return low_; }
    Point3 high() const { return high_; }

    // Whether one can walk straight from one place to the other. Both are heights of the floor or just above it.
    bool clear(Point3 from, Point3 to, const std::vector<Barrier>& barriers) const;
    // The floor below a point, at most `reach` down.
    bool floor_below(Point3 p, float reach, float& height) const;

    // Marks what the player sees around them.
    void look_around(Point3 player, const std::vector<Barrier>& barriers);
    bool seen_near(Point3 p) const;
    // After dying, the game loads the level again: keeps what was seen if it is still the same one.
    void keep_seen(const FloorPlan& before);

private:
    void add_cells(const Triangle& t);
    bool cell_height(float x, float z, float near, float tolerance, float& height) const;

    std::vector<Piece> pieces_;
    std::vector<Edge> edges_;
    std::unordered_map<std::uint64_t, std::vector<float>> cells_;  // floor heights in each half metre
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> areas_;  // pieces by place
    Point3 low_, high_;
};

// A Zero-G room whose walls are walked on. From above, those are only lines, so it is always shown from one side.
struct RoomView {
    const char* level;
    Point3 low, high;
    // What points right and down on the page, and towards the viewer.
    Point3 right, down, toward;

    bool contains(Point3 p) const {
        return p.x >= low.x && p.x <= high.x && p.y >= low.y && p.y <= high.y && p.z >= low.z && p.z <= high.z;
    }
    // Into the coordinates of a floor plan seen from above. Depth is reduced: the whole room counts as one floor,
    // and only what is far behind is dimmed.
    Point3 place(Point3 p) const;
    Point3 turn(Point3 direction) const;
};
const RoomView* find_room(const char* level, Point3 player);
// The room's surfaces, with those seen edge-on as bands.
FloorPlan room_plan(const RoomView& view, const std::vector<Triangle>& floor);

// The network enemies walk on, which the game's own locator line follows too.
struct PathGraph {
    std::vector<Point3> nodes;
    std::vector<std::pair<std::size_t, std::size_t>> links;
    std::vector<bool> on_wall;  // walls and ceilings: only useful without gravity
};
void add_lifts(PathGraph& graph, const std::vector<Point3>& lift_stops);
// Enemies do not go everywhere, so the network can be in several parts. Links them where the floor allows it.
void join_parts(PathGraph& graph, const FloorPlan& plan);

// From the player to the target, both included. Empty if there is no way.
std::vector<Point3> find_route(const PathGraph& graph, const FloorPlan& plan, Point3 player, Point3 target,
                               const std::vector<Barrier>& barriers);
float length_of(const std::vector<Point3>& route);

// "Find your way to the Growth Chambers" (Chapter 8) has the maze's entrance as its target until the player is through.
// True once they are inside, where that points the wrong way.
bool lost_in_maze(const char* level, Point3 target, Point3 player);

// Where things appear on the page.
struct MapView {
    Point3 center;
    float middle_x = 0, middle_y = 0;  // page position of `center`
    float scale = 10;                  // page units per metre
    float right_x = 1, right_z = 0;    // page direction of the game's x axis: (1, 0) unless turned

    // Turns the map so that `facing` points up.
    void face_up(float facing_x, float facing_z);
    std::pair<float, float> place(Point3 p) const;
    std::pair<float, float> direction(float x, float z) const;  // same turn, no scaling
};

inline constexpr std::array<float, 6> kZoomScales = {0, 5, 8, 12, 18, 27};  // page units per metre; 0 = whole level
inline constexpr int kDefaultStoryZoom = 3, kDefaultSurvivalZoom = 0;
// The scale at which a level fits into the given space. It does not turn then: that would need more room.
float fit_scale(const FloorPlan& plan, float width, float height);
// The next zoom level inwards (+1) or outwards (-1), without those that show less than the whole level's size.
int next_zoom(int level, int step, float whole_level_scale);
// From a closer level to the whole one, and from there back to `close`, or the first one that is really closer.
int other_zoom(int level, int close, float whole_level_scale);

}  // namespace companion
