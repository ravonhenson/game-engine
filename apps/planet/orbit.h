#pragma once
#include <optional>

#include "engine/viewer.h"

namespace planet_view {
using engine::planet::Direction;
using engine::planet::fade;
using engine::planet::Point;
using engine::planet::Viewer;

inline constexpr double eye_height = 1.7;  // Meters above the feet

// The editor's camera. Looks at a place from any distance, straight down from space and level
// from just over the ground or water.
class Orbit {
public:
    static constexpr double lowest = 1, highest = 340'000;

    Viewer viewer(const engine::planet::Surface& surface) const;
    void drag(float dx, float dy, float window_height);  // Pulls the ground along
    void turn(float dx);
    void zoom(float steps);
    void face(Direction place);
    void overlook(Direction place, Direction ahead, double meters, double pitchDown);
    void face_north() {
        heading_ = 0;
        level_   = -.05f;
    }
    void fly_to(Direction place);  // Comes down all the way there
    // Takes over from a view on foot. Sunk is how far the feet were under water.
    void leave(Direction feet, Direction forward, float pitch, double target, double sunk);
    // Eases toward the requested distance. Detail is the clearance that the ground on
    // screen was made for, which the descent waits for.
    void advance(double seconds, double radius, double detail, double nearest);
    bool descending() const { return target_ < .7 * distance_; }
    bool down() const { return target_ <= lowest && distance_ <= lowest * 1.2; }

    Direction focus() const;
    Direction east() const;
    Direction north() const;
    Direction forward() const;
    double distance() const { return distance_; }
    double longitude() const { return longitude_; }
    double latitude() const { return latitude_; }
    float level_pitch() const { return level_; }

private:
    double longitude_ = -.6, latitude_ = .35, heading_ = 0;
    double distance_ = 140'000, target_ = 140'000;
    double scenic_distance_ = 0, scenic_pitch_ = 0;
    double sunk_ = 0;
    float level_ = -.05f;  // Pitch on the ground
    std::optional<Direction> goal_;
};
}  // namespace planet_view
