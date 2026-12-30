#pragma once
#include "engine/camera.h"
#include "engine/scene.h"
#include "engine/surface.h"

namespace engine::planet {
// Someone looking at a planet from anywhere between the ground and space. View space is
// centered on the eye with the local up along Y, so numbers stay small where precision
// matters. Everything drawn together with a planet lies in this space.
struct Viewer {
    Point position;
    Direction right, up, back;
    float pitch;
    double clearance;  // Meters above the ground or water below

    Viewer(Point position, Direction forward, double pitch, double clearance);
    Vec3 to_view(Point place) const;
    Vec3 turn_view(Direction v) const;
    Direction turn_planet(Vec3 v) const;
    Quaternion rotation() const { return rotation_to(right, up, back); }  // Planet to view
    // Moves an object to a place on the planet. The rotation is from the model to the planet,
    // such as standing() or the state of a Mover.
    void put(Draw& draw, Point place, Quaternion rotation) const;
    Camera camera(double radius) const;
    // Where depth begins, which limits how close together distant things can be.
    static double nearest(double clearance) { return .2 + .1 * clearance; }
};
// Rises from 0 to 1 between two distances, evenly in magnitude.
double fade(double distance, double low, double high);
}  // namespace engine::planet
