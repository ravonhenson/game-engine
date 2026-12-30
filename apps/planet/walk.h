#pragma once
#include "engine/input.h"
#include "engine/regions.h"
#include "generator.h"
#include "orbit.h"

namespace planet_view {
using engine::planet::Planet;

// A test character for trying out a planet on foot. Its pace, keys and limits belong to this
// app. Games bring their own on top of engine::planet::Regions. Keeps references to the world.
class Walk {
public:
    Walk(const World& world, Direction start, Direction forward, float pitch);
    // Whether a cell is land, and whether this very spot is dry enough to land on.
    static bool allowed(const Planet& planet, std::int32_t cell);
    static bool can_land(const World& world, Direction place);
    // Somewhere to stand close to the middle of a cell, or to a place.
    static Direction dry_spot(const World& world, std::int32_t cell);
    static Direction dry_spot(const World& world, Direction place);

    void look(float dx, float dy);  // Pointer movement in points
    void steer(const engine::Input& input);
    void step();  // One 60 Hz tick
    // Alpha is the share of the next tick already elapsed.
    Viewer viewer(double alpha) const;

    Direction direction() const;
    Direction forward() const { return forward_; }
    float pitch() const { return pitch_; }
    std::int32_t cell() const { return cell_; }
    double height() const;      // Feet above sea level
    double underwater() const;  // Depth of the feet, zero on dry land
    float speed() const;

private:
    const World& world_;
    engine::planet::Regions regions_;
    engine::planet::Mover hero_;
    Direction forward_;
    float pitch_, ahead_ = 0, right_ = 0;
    bool fast_ = false, impulse_ = false;
    std::int32_t cell_;
    Point before_, now_;  // Feet at the last two ticks
};
}  // namespace planet_view
