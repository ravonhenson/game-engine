#pragma once
#include <cmath>

#include "engine/planet.h"

// Vector arithmetic on planet positions and directions.
// Only + - * / and square roots, which IEEE 754 rounds identically on every
// machine. Library sin, exp and pow differ between platforms, so none appear here.
namespace engine::planet {
inline Direction operator+(Direction a, Direction b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Direction operator-(Direction a, Direction b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Direction operator*(Direction a, double k) {
    return {a.x * k, a.y * k, a.z * k};
}
inline double dot(Direction a, Direction b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Direction cross(Direction a, Direction b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(Direction a) {
    return std::sqrt(dot(a, a));
}
inline Direction normalize(Direction a) {
    return a * (1 / length(a));
}
}  // namespace engine::planet
