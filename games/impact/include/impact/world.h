#pragma once

#include <cstdint>
#include <memory>
#include <variant>
#include <vector>

#include "engine/physics.h"

namespace impact {
inline constexpr unsigned tick_rate = 60;
enum class Kind { floor, pier, footing, inset, trim, coping, masonry, projectile };

struct Piece {
    Kind kind;
    std::variant<engine::physics::Box, engine::physics::Sphere> shape;
    int row = 0, column = 0;
};

struct Object {
    Piece piece;
    engine::physics::Pose pose;
};
struct Snapshot {
    std::uint64_t tick;
    std::vector<Object> objects;
};
using PublishedSnapshot = std::shared_ptr<const Snapshot>;

// Physics handles and ECS entities stay on the simulation thread.
class World {
public:
    World();
    ~World();
    void step();
    void restart();
    [[nodiscard]] std::uint64_t tick() const;
    [[nodiscard]] PublishedSnapshot snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace impact
