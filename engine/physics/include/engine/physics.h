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

// Upright box in a Y-up world. Position is the point between the feet.
struct CharacterSettings {
    Vec3 position{};
    float height            = 1.8f;
    float half_width        = .3f;  // Both X and Z
    float step_height       = .35f;
    float max_slope_degrees = 45.f;  // [1, 90)
};
struct CharacterState {
    Vec3 position{};
    Vec3 velocity{};  // Actual displacement over the last tick, in meters per second.
    bool grounded{};
};

class Character {
public:
    Character()                             = default;
    bool operator==(const Character&) const = default;

private:
    friend class World;
    explicit Character(std::uint64_t ticket) : ticket_(ticket) {}
    std::uint64_t ticket_{};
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

    [[nodiscard]] Character create_character(CharacterSettings settings = {});
    // World-space XZ velocity persists until replaced. Y must be zero.
    bool set_desired_velocity(Character character, Vec3 velocity);
    [[nodiscard]] std::optional<CharacterState> character_state(Character character) const;
    bool remove_character(Character character);

    void step();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace engine::physics
