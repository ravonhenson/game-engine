#pragma once
#include <optional>
#include <span>
#include <variant>

#include "engine/forest.h"

namespace engine::planet {
enum class Target { tree = 1, building = 2, player = 4, object = 8 };
struct Filter {
    bool trees = true, buildings = true, players = true, objects = true;
};
// Games supply their own player and object bounds and persistent IDs.
struct Actor {
    Target kind;
    std::uint64_t id;
    Point center;
    double radius;
};
struct Hit {
    Target kind;
    std::uint64_t id;  // Foundation ID for a building. Trees use site instead.
    Tile site;
    Point point;
    double distance;
};
// Local queries in planet coordinates. Trunks are cylinders and building parts are oriented boxes.
// The caller can clip a ray at terrain or water. Tree queries cover up to 128 m.
std::optional<Hit> raycast(const Surface& surface, Point origin, Direction direction, double meters,
                           Filter filter = {}, std::span<const Actor> actors = {});
// One hit per intersecting shape. Distance is from the query center to the nearest point.
std::vector<Hit> overlap(const Surface& surface, Point center, double radius, Filter filter = {},
                         std::span<const Actor> actors = {});

struct PlacePad {
    Direction center;
    double radius;
};
struct Build {
    std::uint64_t pad;
    std::vector<BuildingBlock> parts;
};
struct RemoveBuilding {
    std::uint64_t pad;
};
struct RemovePad {
    std::uint64_t pad;
};
using Interaction = std::variant<PlacePad, Build, RemoveBuilding, RemovePad>;
// Preview without mutation. Re-evaluate at commit time and apply the returned edit transaction.
// A pad clears generated vegetation. Supplied player and object bounds block placement.
Edits plan(const Surface& surface, const Interaction& command, std::span<const Actor> actors = {});
}  // namespace engine::planet
