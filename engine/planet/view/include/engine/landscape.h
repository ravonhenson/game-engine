#pragma once
#include <array>
#include <memory>
#include <vector>

#include "engine/engine.h"
#include "engine/viewer.h"

namespace engine::planet {
// Draws a planet at every scale, from space down to the feet of the viewer. Finer ground
// is built on another thread and replaces the coarser kind when complete. It knows nothing
// about who is looking or what the rules are there.
class Landscape {
public:
    // Give these to Engine::open next to each other, in this order. The first is the sky and
    // the second the ground. A game may supply its own shaders for the same inputs instead.
    static constexpr std::size_t effects = 2;
    static std::array<EffectProgram, effects> styles();

    // First is the slot of the sky. The engine and the surface must outlive this.
    Landscape(Engine& app, const Surface& surface, EffectId first);
    ~Landscape();  // Frees the meshes
    Landscape(const Landscape&) = delete;

    struct Pace {
        double lead         = 1;  // Below one, prepares for descending to this share of the height
        double milliseconds = 3;  // Time to spend on uploads
    };
    void follow(const Viewer& viewer, Pace pace);  // Call every frame
    void follow(const Viewer& viewer) { follow(viewer, {}); }
    // Synchronize with pending terrain work and apply one transaction to the live planet.
    void apply(Surface& surface, Planet& owner, Edits edits, const Viewer& viewer);
    void settle(const Viewer& viewer);  // Waits until everything is in place
    bool ready() const;                 // Whether there is anything to show yet
    // The clearance that the ground now on screen was made for.
    double detail() const;
    struct EditStats {
        std::size_t terrain_rebuilt, terrain_resident, roofs_resident;
    };
    EditStats edit_stats() const;

    // Everything to render, except what the game adds. Place that with Viewer::put. Its draws
    // use the engine's own surface unless they choose another effect. The planet uses the first
    // seven lighting parameters. The sun is a direction in the planet's axes.
    struct Frame {
        Camera camera;
        Lighting lighting{};
        std::vector<Draw> draws{};
    };
    // The planet resolve applies distance haze to terrain and all added opaque draws.
    // Optional clouds use the planet seed and stop at the nearest opaque surface.
    // Separate clocks in seconds keep cloud wind independent of wave and river motion.
    // Both default to zero for still previews.
    // Near the surface a stable origin keeps world-space history stationary.
    // Rebase it after a short walk and use origin->put for added objects.
    Frame frame(const Viewer& viewer, Direction sun, bool clouds = false, double cloud_seconds = 0,
                double water_seconds = 0, const Viewer* origin = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace engine::planet
