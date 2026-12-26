#include "companion_map_reader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <unordered_map>

#include "cpu.h"
#include "elf_loader.h"
#include "guest_util.h"
#include "log.h"
#include "objects.h"

namespace companion {
namespace {

constexpr u32 kMinPtr = 0x10000u;
constexpr u32 kObjectBody = 0x58u, kObjectCollisionGroup = 0x118u;
constexpr u32 kFloorGroup = 1u;  // walls are 2, ceilings 4 and 8
constexpr u32 kBodyShape = 0xc0u;
constexpr u32 kShapeType = 0x04u, kShapeMesh = 0x30u, kTriangleMeshShape = 0x15u;
constexpr u32 kMeshScale = 0x04u, kMeshPartCount = 0x18u, kMeshParts = 0x20u;
// btIndexedMesh
constexpr u32 kPartSize = 0x20u, kPartTriangles = 0x00u, kPartIndices = 0x04u, kPartIndexStride = 0x08u, kPartVertexCount = 0x0cu,
              kPartVertices = 0x10u, kPartVertexStride = 0x14u, kPartIndexType = 0x18u, kPartVertexType = 0x1cu;
constexpr u32 kTypeFloat = 0u, kTypeInteger = 2u, kTypeShort = 3u;  // PHY_ScalarType
constexpr u32 kMaxParts = 4096u, kMaxTriangles = 200000u;
constexpr u32 kWorldPathFinder = 0x360u, kWorldObjective = 0xf4u, kWorldFlags = 0x388u, kFlagZeroG = 1u;
constexpr u32 kPathNodeLinks = 0x1cu, kPathNodePosition = 0x28u, kPathNodeSize = 0x44u, kPathNodeWall = 2u;
constexpr std::size_t kMaxPathNodes = 2048u, kMaxPathLinks = 64u;
constexpr u32 kUseEnabled = 0x174u, kStompBoxBroken = 0x219u, kDoorState = 0x1e4u;
constexpr u32 kDoorLock = 0x1ecu, kDoorLockCount = 0x170u, kDoorHazardLock = 0x3c0u;
constexpr u32 kSlotIsAlive = 0x110u;
constexpr float kDoorHalfWidth = 1.1f;
constexpr float kMovedEnough = 0.5f;

bool readable(u32 p, u32 size) { return p >= kMinPtr && mem::range_mapped(p, size); }
Point3 point(const objs::Vec3& v) { return {v.x, v.y, v.z}; }
bool usable(const Point3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

enum class Class { other, level, door, locker, stomp_box, pickup, battery, node_lock, oxygen, bench, store, lift_stop, spawn_zone, enemy };
struct Known {
    Class kind = Class::other;
    EnemyKind enemy = EnemyKind::slasher;
};

// By the address of the class's method table: far quicker than its name.
Known class_of(u32 object) {
    static const auto known = [] {
        std::unordered_map<u32, Known> out;
        const auto add = [&](const char* symbol, Class kind, EnemyKind enemy = EnemyKind::slasher) {
            if (const u32 table = elf::find(symbol)) out[table + 8] = {kind, enemy};
        };
        add("_ZTV15GameObjectLevel", Class::level);
        add("_ZTV14GameObjectDoor", Class::door);
        add("_ZTV16GameObjectLocker", Class::locker);
        add("_ZTV18GameObjectStompBox", Class::stomp_box);
        add("_ZTV16GameObjectPickup", Class::pickup);
        add("_ZTV19GameObjectPowerCell", Class::battery);
        add("_ZTV23GameObjectPowerNodeLock", Class::node_lock);
        add("_ZTV12GameObjectO2", Class::oxygen);
        add("_ZTV5Bench", Class::bench);
        add("_ZTV5Store", Class::store);
        add("_ZTV18GameObjectLiftStop", Class::lift_stop);
        add("_ZTV19GameObjectSpawnZone", Class::spawn_zone);
        add("_ZTV17GameObjectSlasher", Class::enemy, EnemyKind::slasher);
        add("_ZTV16GameObjectLurker", Class::enemy, EnemyKind::lurker);
        add("_ZTV18GameObjectExploder", Class::enemy, EnemyKind::exploder);
        add("_ZTV18GameObjectPregnant", Class::enemy, EnemyKind::pregnant);
        add("_ZTV15GameObjectSwarm", Class::enemy, EnemyKind::swarm);
        add("_ZTV15GameObjectBrute", Class::enemy, EnemyKind::brute);
        add("_ZTV14GameObjectBoss", Class::enemy, EnemyKind::boss);
        return out;
    }();
    if (!readable(object, 4)) return {};
    const auto it = known.find(mem::r32(object));
    return it == known.end() ? Known{} : it->second;
}

// ---------------------------------------------------------------- the floor

// The mesh of a floor object, or 0.
u32 floor_mesh(u32 object) {
    static const u32 mesh_table = elf::find("_ZTV26btTriangleIndexVertexArray");
    if (!mesh_table || !readable(object, kObjectCollisionGroup + 4) || mem::r32(object + kObjectCollisionGroup) != kFloorGroup) return 0;
    const u32 body = mem::r32(object + kObjectBody);
    if (!readable(body, kBodyShape + 4)) return 0;
    const u32 shape = mem::r32(body + kBodyShape);
    if (!readable(shape, kShapeMesh + 4) || mem::r32(shape + kShapeType) != kTriangleMeshShape) return 0;
    const u32 mesh = mem::r32(shape + kShapeMesh);
    return readable(mesh, kMeshParts + 4) && mem::r32(mesh) == mesh_table + 8 ? mesh : 0;
}

void read_mesh(u32 mesh, std::vector<Triangle>& out) {
    const u32 count = mem::r32(mesh + kMeshPartCount), parts = mem::r32(mesh + kMeshParts);
    if (!count || count > kMaxParts || !readable(parts, count * kPartSize)) return;
    const Point3 scale{objs::rf(mesh + kMeshScale), objs::rf(mesh + kMeshScale + 4), objs::rf(mesh + kMeshScale + 8)};
    for (u32 part = parts; part < parts + count * kPartSize; part += kPartSize) {
        const u32 triangles = mem::r32(part + kPartTriangles), indices = mem::r32(part + kPartIndices);
        const u32 index_stride = mem::r32(part + kPartIndexStride), index_type = mem::r32(part + kPartIndexType);
        const u32 vertex_count = mem::r32(part + kPartVertexCount), vertices = mem::r32(part + kPartVertices);
        const u32 vertex_stride = mem::r32(part + kPartVertexStride);
        if (!triangles || triangles > kMaxTriangles || !vertex_count || vertex_count > kMaxTriangles || index_stride > 64 ||
            vertex_stride < 12 || vertex_stride > 256 || mem::r32(part + kPartVertexType) != kTypeFloat ||
            (index_type != kTypeInteger && index_type != kTypeShort) || !readable(indices, triangles * index_stride) ||
            !readable(vertices, vertex_count * vertex_stride)) continue;
        const u32 index_size = index_type == kTypeInteger ? 4 : 2;
        if (index_stride < 3 * index_size) continue;
        for (u32 i = 0; i < triangles; ++i) {
            Triangle t;
            bool ok = true;
            for (u32 k = 0; k < 3 && ok; ++k) {
                const u32 at = indices + i * index_stride + k * index_size;
                const u32 index = index_size == 4 ? mem::r32(at) : mem::r16(at);
                if (!(ok = index < vertex_count)) break;
                const u32 v = vertices + index * vertex_stride;
                t[k] = {objs::rf(v) * scale.x, objs::rf(v + 4) * scale.y, objs::rf(v + 8) * scale.z};
                ok = usable(t[k]);
            }
            if (ok) out.push_back(t);
        }
    }
}

// ---------------------------------------------------------------- the path network

PathGraph read_paths(u32 world) {
    PathGraph out;
    const u32 list = world + kWorldPathFinder;
    if (!readable(list, 4)) return out;
    std::vector<u32> nodes;
    std::unordered_map<u32, std::size_t> index;
    u32 at = mem::r32(list);
    for (std::size_t guard = 0; at != list && guard < kMaxPathNodes && readable(at, 12); ++guard, at = mem::r32(at)) {
        const u32 node = mem::r32(at + 8);
        if (!readable(node, kPathNodeSize)) continue;
        index.emplace(node, nodes.size());
        nodes.push_back(node);
        out.nodes.push_back({objs::rf(node + kPathNodePosition), objs::rf(node + kPathNodePosition + 4), objs::rf(node + kPathNodePosition + 8)});
        out.on_wall.push_back(mem::r32(node) == kPathNodeWall);
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const u32 links = nodes[i] + kPathNodeLinks;
        at = mem::r32(links);
        for (std::size_t guard = 0; at != links && guard < kMaxPathLinks && readable(at, 12); ++guard, at = mem::r32(at)) {
            const u32 link = mem::r32(at + 8);
            if (!readable(link, 8) || mem::r32(link) != nodes[i]) continue;
            if (const auto other = index.find(mem::r32(link + 4)); other != index.end()) out.links.push_back({i, other->second});
        }
    }
    return out;
}

// ---------------------------------------------------------------- objects

DoorMark read_door(u32 object) {
    DoorMark door;
    const objs::Box box = objs::bounds(object);
    Point3 middle = point(objs::pos(object));
    const objs::Vec3 front = objs::facing(object);
    const float length = std::hypot(front.x, front.z);
    const float across_x = length > 0.1f ? front.z / length : 1.0f, across_z = length > 0.1f ? -front.x / length : 0.0f;
    // The doorway's middle: some doors have their origin beside it. An open door's box can be anywhere.
    if (!objs::empty(box) && std::fabs(across_x) > 0.9f && box.hi.x - box.lo.x < 4) middle.x = (box.lo.x + box.hi.x) * 0.5f;
    if (!objs::empty(box) && std::fabs(across_z) > 0.9f && box.hi.z - box.lo.z < 4) middle.z = (box.lo.z + box.hi.z) * 0.5f;
    door.line = {{middle.x - across_x * kDoorHalfWidth, middle.y, middle.z - across_z * kDoorHalfWidth},
                 {middle.x + across_x * kDoorHalfWidth, middle.y, middle.z + across_z * kDoorHalfWidth}};
    door.open = mem::r32(object + kDoorState) - 4u <= 2u;  // GameObjectDoor::isOpen
    // The tests of GameObjectDoor::onOpen (see door_lock.h). Its state is no help: far away it is 0 for every door.
    door.locked = !door.open && (mem::r8(object + kDoorLock) || s32(mem::r32(object + kDoorLockCount)) > 0 || mem::r8(object + kDoorHazardLock));
    return door;
}

// What belongs to the current level. Only touched on the main thread.
struct Level {
    std::string name;
    u32 world = 0;
    std::vector<u32> meshes;
    std::vector<Triangle> triangles;
    std::shared_ptr<FloorPlan> floor;
    PathGraph paths;
    const RoomView* room = nullptr;  // the one `room_floor` belongs to
    std::shared_ptr<FloorPlan> room_floor;
    // The last time the surroundings and the route were worked out.
    std::optional<Point3> looked_from;
    std::size_t doors_shut = 0;
    Point3 target;
    bool had_target = false;
    std::vector<Point3> route;
} g_level;

void load_level(const std::string& name, u32 world, std::vector<u32> meshes, const std::vector<Point3>& lift_stops) {
    const auto began = std::chrono::steady_clock::now();
    std::vector<Triangle> triangles;
    for (const u32 mesh : meshes) read_mesh(mesh, triangles);
    auto floor = std::make_shared<FloorPlan>(triangles);
    if (g_level.floor && g_level.name == name) floor->keep_seen(*g_level.floor);
    const std::size_t count = triangles.size();
    g_level = {};
    g_level.name = name;
    g_level.world = world;
    g_level.meshes = std::move(meshes);
    g_level.triangles = std::move(triangles);
    g_level.floor = std::move(floor);
    g_level.paths = read_paths(world);
    add_lifts(g_level.paths, lift_stops);
    join_parts(g_level.paths, *g_level.floor);
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - began;
    LOGI("companion: map of %s: %zu floor triangles, %zu pieces, %zu path nodes, %.1f ms", name.c_str(), count,
         g_level.floor->pieces().size(), g_level.paths.nodes.size(), took.count());
}

float apart(Point3 a, Point3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

// Shows the Zero-G room the player is in from its side, if it is one of those that need it.
void show_room(MapState& out, u32 world) {
    const RoomView* room = mem::r32(world + kWorldFlags) & kFlagZeroG ? find_room(g_level.name.c_str(), out.player) : nullptr;
    if (!room) return;
    if (g_level.room != room) {
        g_level.room = room;
        g_level.room_floor = std::make_shared<FloorPlan>(room_plan(*room, g_level.triangles));
    }
    out.room = true;
    out.floor = g_level.room_floor;
    const auto outside = [&](const auto& mark) { return !room->contains(mark.at); };
    std::erase_if(out.marks, outside);
    std::erase_if(out.enemies, outside);
    std::erase_if(out.doors, [&](const DoorMark& door) { return !room->contains(door.line.a) || !room->contains(door.line.b); });

    // Doors on both sides of the room are at the same place on the page: only the one that leads on is of use.
    const auto middle = [](const DoorMark& door) {
        return Point3{(door.line.a.x + door.line.b.x) * 0.5f, door.line.a.y, (door.line.a.z + door.line.b.z) * 0.5f};
    };
    const auto leaves = std::find_if(out.route.begin(), out.route.end(), [&](Point3 p) { return !room->contains(p); });
    if (leaves != out.route.end() && leaves != out.route.begin()) {
        const Point3 exit = *(leaves - 1);
        const auto next = std::min_element(out.doors.begin(), out.doors.end(), [&](const auto& a, const auto& b) {
            return apart(middle(a), exit) < apart(middle(b), exit);
        });
        if (next != out.doors.end()) out.doors = {DoorMark(*next)};
        out.target = exit;
        out.route.erase(leaves, out.route.end());
    } else if (out.has_target && !room->contains(out.target)) {
        if (std::any_of(out.doors.begin(), out.doors.end(), [](const auto& door) { return !door.locked; })) {
            std::erase_if(out.doors, [](const auto& door) { return door.locked; });
        }
        // The target's direction means nothing in this view. Point to the only way out instead, if there is just one.
        out.target_hidden = out.doors.size() != 1 || out.doors.front().locked;
        if (!out.target_hidden) out.target = middle(out.doors.front());
        out.route.clear();
    }

    const auto turn = [&](float& x, float& y, float& z) {
        const Point3 d = room->turn({x, y, z});
        x = d.x, y = 0, z = d.z;
    };
    out.player = room->place(out.player);
    out.player.y += kPlayerHeight;
    turn(out.facing_x, out.facing_y, out.facing_z);
    for (Point3& p : out.route) p = room->place(p);
    out.target = room->place(out.target);
    for (Mark& mark : out.marks) mark.at = room->place(mark.at);
    for (DoorMark& door : out.doors) door.line = {room->place(door.line.a), room->place(door.line.b)};
    for (EnemyMark& enemy : out.enemies) {
        enemy.at = room->place(enemy.at);
        turn(enemy.facing_x, enemy.facing_y, enemy.facing_z);
    }
}

}  // namespace

MapState read_map(u32 player, u32 world, const std::string& level) {
    MapState out;
    if (!readable(world, kWorldFlags + 4)) return out;
    out.player = point(objs::pos(player));
    if (!usable(out.player)) return out;
    if (const objs::Vec3 f = objs::facing(player); std::hypot(f.x, f.y, f.z) > 0.1f) {
        out.facing_x = f.x, out.facing_y = f.y, out.facing_z = f.z;
    }

    std::vector<u32> meshes;
    std::vector<Point3> lift_stops;
    std::vector<Mark> items;
    for (const u32 object : objs::world_objects(world)) {
        const Known known = class_of(object);
        if (known.kind == Class::other) continue;
        if (known.kind == Class::level) {
            if (const u32 mesh = floor_mesh(object)) meshes.push_back(mesh);
            continue;
        }
        if (objs::is_destroyed(object) || (objs::is_hidden(object) && known.kind != Class::spawn_zone)) continue;
        const Point3 at = point(objs::pos(object));
        if (!usable(at)) continue;
        const auto enabled = [&] { return mem::r8(object + kUseEnabled) != 0; };
        switch (known.kind) {
        case Class::door: out.doors.push_back(read_door(object)); break;
        case Class::locker:
            if (enabled()) items.push_back({MarkKind::items, at});
            break;
        case Class::stomp_box:
            if (!mem::r8(object + kStompBoxBroken)) items.push_back({MarkKind::items, at});
            break;
        case Class::pickup: items.push_back({MarkKind::items, at}); break;
        case Class::battery: items.push_back({MarkKind::battery, at}); break;
        case Class::node_lock:
            if (enabled()) out.marks.push_back({MarkKind::node_lock, at});
            break;
        case Class::oxygen: out.marks.push_back({MarkKind::oxygen, at}); break;
        case Class::bench: out.marks.push_back({MarkKind::bench, at}); break;
        case Class::store: out.marks.push_back({MarkKind::store, at}); break;
        case Class::lift_stop:
            lift_stops.push_back(at);
            out.marks.push_back({MarkKind::lift, at});
            break;
        case Class::spawn_zone: out.marks.push_back({MarkKind::spawn_point, at}); break;
        case Class::enemy: {
            if (!(guest::vcall(object, kSlotIsAlive) & 0xff)) break;
            const objs::Vec3 f = objs::facing(object);
            out.enemies.push_back({known.enemy, at, f.x, f.y, f.z});
            break;
        }
        default: break;
        }
    }
    if (meshes.empty()) return out;
    if (g_level.name != level || g_level.world != world || g_level.meshes != meshes) load_level(level, world, std::move(meshes), lift_stops);
    out.floor = g_level.floor;

    static const u32 fn_target = elf::find("_ZNK9GameWorld18getObjectiveTargetEv");
    const u32 target = fn_target && mem::r32(world + kWorldObjective) >= kMinPtr ? cpu::call(fn_target, {world}) : 0;
    if (readable(target, kObjectBody + 4)) {
        out.target = point(objs::pos(target));
        out.has_target = usable(out.target);
        out.target_unknown = out.has_target && lost_in_maze(level.c_str(), out.target, out.player);
        if (out.target_unknown) out.has_target = false;
    }

    std::vector<Barrier> shut;
    for (const DoorMark& door : out.doors) {
        if (!door.open) shut.push_back(door.line);
    }
    const bool target_changed = out.has_target != g_level.had_target || (out.has_target && apart(out.target, g_level.target) > kMovedEnough);
    if (!g_level.looked_from || apart(*g_level.looked_from, out.player) > kMovedEnough || shut.size() != g_level.doors_shut || target_changed) {
        g_level.looked_from = out.player;
        g_level.doors_shut = shut.size();
        g_level.target = out.target;
        g_level.had_target = out.has_target;
        g_level.floor->look_around(out.player, shut);
        g_level.route = out.has_target ? find_route(g_level.paths, *g_level.floor, out.player, out.target, shut) : std::vector<Point3>{};
    }
    out.route = g_level.route;
    if (!out.route.empty()) out.route.front() = {out.player.x, out.player.y - kPlayerHeight, out.player.z};
    out.target_m = out.route.empty() ? apart(out.player, out.target) : length_of(out.route);
    for (const Mark& item : items) {
        if (g_level.floor->seen_near(item.at)) out.marks.push_back(item);
    }
    show_room(out, world);
    return out;
}

}  // namespace companion
