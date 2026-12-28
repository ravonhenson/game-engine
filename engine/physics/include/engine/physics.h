#pragma once
#include <cstdint>
#include <memory>
#include <optional>

#include "engine/transform.h"

namespace engine::physics {
// Distances in meters, time in seconds. Shapes are centered on the body origin.
struct Box {
    Vec3 half_extents;
};
struct Sphere {
    float radius;
};
struct Pose {
    Vec3 position{};
    Quaternion rotation{};
};
enum class Motion { fixed, dynamic };
struct BodySettings {
    Motion motion = Motion::dynamic;
    Pose pose{};
    Vec3 linear_velocity{};
};
struct Settings {
    unsigned max_bodies = 1024;
    unsigned tick_rate  = 60;
    Vec3 gravity{0, -9.81f, 0};
};

// A non-owning runtime reference. A default, removed or foreign body never resolves.
class Body {
public:
    Body()                             = default;
    bool operator==(const Body&) const = default;

private:
    friend class World;
    Body(std::uint32_t index, std::uint64_t ticket) : index_(index), ticket_(ticket) {}
    std::uint32_t index_{};
    std::uint64_t ticket_{};
};

// One owner thread per world. The caller decides when to advance each fixed tick.
class World {
public:
    explicit World(Settings settings = {});
    ~World();

    [[nodiscard]] Body create(Box box, BodySettings settings = {});
    [[nodiscard]] Body create(Sphere sphere, BodySettings settings = {});
    [[nodiscard]] std::optional<Pose> pose(Body body) const;
    bool remove(Body body);
    void step();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace engine::physics
