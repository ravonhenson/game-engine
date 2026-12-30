#include "orbit.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "engine/planet_math.h"

namespace planet_view {
namespace planet = engine::planet;
using std::numbers::pi;

Direction Orbit::focus() const {
    const double c = std::cos(latitude_);
    return {c * std::sin(longitude_), std::sin(latitude_), c * std::cos(longitude_)};
}
Direction Orbit::east() const {
    return {std::cos(longitude_), 0, -std::sin(longitude_)};
}
Direction Orbit::north() const {
    const double s = std::sin(latitude_);
    return {-s * std::sin(longitude_), std::cos(latitude_), -s * std::cos(longitude_)};
}
Direction Orbit::forward() const {
    return north() * std::cos(heading_) + east() * std::sin(heading_);
}

Viewer Orbit::viewer(const planet::Surface& surface) const {
    std::int32_t cell = 0;
    // Take off from wherever the feet were, which may be under water.
    const double sunk = sunk_ * (1 - fade(distance_, 1, 12));
    auto top          = [&](Direction d) {
        return surface.radius() + surface.exterior(d, cell) + std::max(0., surface.depth(d, cell)) -
               sunk;
    };
    const auto place = focus();
    // Tip over from level to straight down on the way up, keeping the place in the middle.
    const double away = distance_ - lowest, tip = fade(distance_, 2, 8000);
    double down = -level_ + (pi / 2 + level_) * tip;
    if (scenic_distance_ > 0) {
        const double ratio = std::max(distance_ / scenic_distance_, scenic_distance_ / distance_);
        down += (scenic_pitch_ - down) * (1 - fade(ratio, 1., 5.));
    }
    const double slant = std::max(down, .15);
    const auto at      = place * (top(place) + eye_height + away * std::sin(slant)) -
                    forward() * (away * std::cos(slant));
    // Hills may stand between.
    const auto up      = planet::normalize(at);
    const double floor = top(up), height = std::max(planet::length(at), floor + eye_height);
    return {up * height, forward(), -down, height - floor};
}

void Orbit::drag(float dx, float dy, float window_height) {
    if (dx || dy) goal_.reset();
    // Keep the ground under the pointer while dragging, or glide over it when low.
    const double turn = std::min(
        .006, 2 * std::max(distance_, 20.) / (window_height * engine::view_focal_length * 100'000));
    const double s = std::sin(heading_), c = std::cos(heading_);
    const double toward_east = -dx * c + dy * s, toward_north = dy * c + dx * s;
    latitude_ = std::clamp(latitude_ + toward_north * turn, -pi / 2, pi / 2);
    longitude_ =
        std::remainder(longitude_ + toward_east * turn / std::max(.1, std::cos(latitude_)), 2 * pi);
}
void Orbit::turn(float dx) {
    heading_ = std::remainder(heading_ + dx * .0035, 2 * pi);
}
void Orbit::zoom(float steps) {
    if (!steps) return;
    if (steps < 0) goal_.reset();
    target_ = std::clamp(target_ * std::exp(-.35 * steps), lowest, highest);
    if (steps > 0 && target_ < 3) target_ = lowest;
}
void Orbit::face(Direction place) {
    longitude_ = std::atan2(place.x, place.z);
    latitude_  = std::atan2(place.y, std::sqrt(place.x * place.x + place.z * place.z));
}
void Orbit::overlook(Direction place, Direction ahead, double meters, double pitchDown) {
    face(place);
    heading_  = std::atan2(planet::dot(ahead, east()), planet::dot(ahead, north()));
    distance_ = target_ = scenic_distance_ = meters;
    scenic_pitch_                          = pitchDown;
}
void Orbit::fly_to(Direction place) {
    goal_   = place;
    target_ = lowest;
}
void Orbit::leave(Direction feet, Direction forward, float pitch, double target, double sunk) {
    face(feet);
    heading_  = std::atan2(planet::dot(forward, east()), planet::dot(forward, north()));
    level_    = pitch;
    distance_ = lowest;
    target_   = target;
    sunk_     = sunk;
    goal_.reset();
}
void Orbit::advance(double seconds, double radius, double detail, double nearest) {
    double low = std::max(lowest, nearest);
    if (goal_) {
        const auto from = focus();
        const auto next = planet::normalize(from + (*goal_ - from) * (1 - std::exp(-5 * seconds)));
        const double left = planet::length(*goal_ - next) * radius;
        face(left < .02 ? *goal_ : next);
        // Stay high enough to see the way there.
        low = std::max(low, 1.5 * left);
    }
    // Wait for finer ground before coming close to it.
    low               = std::max(low, .3 * (detail - 4));
    const double goal = std::max(target_, low), from = std::log(distance_);
    double step = (std::log(goal) - from) * (1 - std::exp(-7 * seconds));
    step        = std::clamp(step, -6 * seconds, 6 * seconds);
    if (target_ < distance_) step = std::min(step, 0.);
    if (low > distance_ && nearest <= distance_ && detail > 4 && target_ < distance_) step = 0;
    distance_ = std::exp(from + step);
    if (std::abs(distance_ / goal - 1) < .02 && goal <= lowest) distance_ = goal;
    // North comes back up on the way to space.
    heading_ -= heading_ * (1 - std::exp(-3 * seconds)) * fade(distance_, 15'000, 60'000);
    level_ +=
        (-.05f - level_) * float(1 - std::exp(-2 * seconds)) * float(fade(distance_, 10, 2000));
}
}  // namespace planet_view
