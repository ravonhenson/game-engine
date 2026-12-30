#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <variant>

#include "engine/region.h"

namespace engine::planet {
// A character or body that keeps its identity as it crosses from hex to hex.
class Mover {
public:
    Mover()                              = default;
    auto operator<=>(const Mover&) const = default;

private:
    friend class Regions;
    explicit Mover(std::uint64_t id) : id_(id) {}
    std::uint64_t id_{};
};
struct MoverState {
    Point position;            // Between the feet of a character or the middle of a body
    Direction velocity{};      // Meters per second in the planet's axes
    Direction spin{};          // Radians per second, for bodies
    Quaternion rotation{};     // From the model to the planet, for bodies
    bool grounded    = false;  // For characters
    std::int32_t hex = -1;
};

// Physics all over a planet. Each occupied hex has its own Region, which appears with the
// first mover in it and goes with the last. A server adds everyone, a client whoever it
// simulates. Nearby movers collide across hex borders. The surface must outlive this.
class Regions {
public:
    explicit Regions(const Surface& surface, unsigned tick_rate = 60);

    // Position and velocity in the settings are ignored in favor of those on the planet.
    [[nodiscard]] Mover add_character(Point feet, Direction velocity = {},
                                      physics::CharacterSettings settings = {});
    [[nodiscard]] Mover add_body(std::variant<physics::Box, physics::Sphere> shape,
                                 const MoverState& state);
    bool remove(Mover mover);
    // Meters per second in the planet's axes. Turned to stay level as the character moves.
    bool set_desired_velocity(Mover character, Direction velocity);
    // One tick. Buoyancy and drag are full-immersion values, scaled here by
    // the fraction of the character's height below the local water surface.
    bool set_vertical_motion(Mover character, physics::VerticalMotion motion);
    [[nodiscard]] std::optional<MoverState> state(Mover mover) const;
    void step();

    // For queries and fixed bodies in an occupied hex. Null in others.
    Region* region(std::int32_t hex);
    std::size_t occupied() const { return regions_.size(); }

private:
    struct Item {
        std::variant<physics::CharacterSettings, physics::Box, physics::Sphere> kind;
        Direction desired{};
        physics::VerticalMotion pending{};
        std::int32_t cell{};
        physics::Character character{};
        physics::Body body{};
        std::int32_t hex = -1;
        Point at{}, supported{};  // Now, and where ground was last loaded for it
    };
    Mover add(Item item, const MoverState& state);
    MoverState read(const Item& item) const;
    void enter(Item& item, std::int32_t hex, const MoverState& state);
    void spawn(Item& item, const MoverState& state);
    void leave(Item& item);
    void support(std::int32_t hex);

    const Surface& surface_;
    unsigned tick_rate_;
    Hexes hexes_;
    // Ordered, so that replays do everything in the same order.
    std::map<std::int32_t, std::unique_ptr<Region>> regions_;
    std::map<std::uint64_t, Item> items_;
    std::uint64_t last_ = 0;
};
}  // namespace engine::planet
