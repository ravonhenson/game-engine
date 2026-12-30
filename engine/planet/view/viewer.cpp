#include "engine/viewer.h"

#include <algorithm>
#include <cmath>

#include "engine/planet_math.h"

namespace engine::planet {
double fade(double distance, double low, double high) {
    const double t =
        std::clamp(std::log(std::max(distance, 1e-3) / low) / std::log(high / low), 0., 1.);
    return t * t * (3 - 2 * t);
}

Viewer::Viewer(Point place, Direction forward, double tilt, double above)
    : position(place), up(normalize(place)), pitch(float(tilt)), clearance(above) {
    back  = normalize(level(forward, up)) * -1;
    right = cross(up, back);
}
Vec3 Viewer::turn_view(Direction v) const {
    return {float(dot(v, right)), float(dot(v, up)), float(dot(v, back))};
}
Vec3 Viewer::to_view(Point place) const {
    return turn_view(place - position);
}
Direction Viewer::turn_planet(Vec3 v) const {
    return right * v.x + up * v.y + back * v.z;
}
Camera Viewer::camera(double radius) const {
    // See past the horizon to the peaks behind it. Depth stays precise by starting
    // farther away as the ground recedes.
    const double high = std::max(0., length(position) - radius);
    return {.pitch    = pitch,
            .nearest  = float(nearest(clearance)),
            .farthest = float(80'000 + std::sqrt(high * (high + 2 * radius)))};
}
void Viewer::put(Draw& draw, Point place, Quaternion rotation) const {
    draw.position = to_view(place);
    draw.rotation = this->rotation() * rotation;
}
}  // namespace engine::planet
