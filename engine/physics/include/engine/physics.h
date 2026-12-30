#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "engine/transform.h"

namespace engine::physics {
// Distances in meters, time in seconds. Shapes are centered on the body origin.
struct Box {
    Vec3 half_extents;
};
struct Sphere {
    float radius;
};
// Fixed ground. Triangles face the side from which they appear counterclockwise.
struct Mesh {
    std::vector<Vec3> vertices;
    std::vector<std::uint32_t> indices;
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
    Vec3 angular_velocity{};  // Radians per second around each axis
};
struct Velocity {
    Vec3 linear{}, angular{};
};
struct Settings {
    unsigned max_bodies = 1024;
    unsigned tick_rate  = 60;
    Vec3 gravity{0, -9.81f, 0};
    // On a planet, everything falls toward this point with the strength above, and
    // up points away from it. Otherwise up is +Y everywhere.
    std::optional<Vec3> center{};
    // Give each character a kinematic body visible to other characters and rigid bodies.
    bool solid_characters = false;
};

// Upright box, or an upright cylinder around a center. Position is between the feet.
struct CharacterSettings {
    Vec3 position{};
    float height            = 1.8f;
    float half_width        = .3f;  // Or the radius of a cylinder
    float step_height       = .35f;
    float max_slope_degrees = 45.f;  // [1, 90)
    Vec3 velocity{};                 // Carried in from another world, such as a fall
};
// Applied for one tick along local up. Buoyancy scales opposing gravity
// (1 balances gravity). Vertical drag is in inverse seconds.
struct VerticalMotion {
    float delta_speed{};  // Impulse per unit mass, m/s
    float buoyancy{};
    float drag{};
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

// A mesh prepared for collisions, which any number of bodies can share.
class Piece {
private:
    friend class World;
    struct Data;
    std::shared_ptr<const Data> data_;
    Vec3 position_{};
};

// One owner thread per world. The caller decides when to advance each fixed tick.
class World {
public:
    explicit World(Settings settings = {});
    ~World();

    [[nodiscard]] Body create(Box box, BodySettings settings = {});
    [[nodiscard]] Body create(Sphere sphere, BodySettings settings = {});
    [[nodiscard]] Body create(const Mesh& mesh, Vec3 position = {});
    // Pieces that share edges belong in one body. Things then move across the joins as if
    // over a single mesh, instead of catching on them.
    [[nodiscard]] Body create(std::span<const Piece> pieces);
    [[nodiscard]] Piece prepare(const Mesh& mesh, Vec3 position = {}) const;
    [[nodiscard]] std::optional<Pose> pose(Body body) const;
    [[nodiscard]] std::optional<Velocity> velocity(Body body) const;
    bool remove(Body body);

    [[nodiscard]] Character create_character(CharacterSettings settings = {});
    // Persists until replaced. Y must be zero, except around a center, where the
    // velocity keeps its speed and is turned to stay level as the character moves.
    bool set_desired_velocity(Character character, Vec3 velocity);
    // Replaces the next tick's input independently of horizontal movement.
    bool set_vertical_motion(Character character, VerticalMotion motion);
    [[nodiscard]] std::optional<CharacterState> character_state(Character character) const;
    bool remove_character(Character character);

    void step();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace engine::physics
