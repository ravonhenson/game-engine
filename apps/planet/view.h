#pragma once
#include "engine/engine.h"
#include "generator.h"
#include "orbit.h"
#include "paint.h"

namespace planet_view {
// The whole planet painted with one kind of data, with its heights exaggerated. Only for
// looking straight down from high above.
class View {
public:
    static constexpr double lowest = 10'000;  // Meters from the ground
    // Its slot among the effects given to Engine::open.
    static constexpr engine::EffectId effect{1};

    explicit View(engine::Engine& app) : app_(app) {}
    void upload(const World& world, Layer layer);
    void forget() { world_ = nullptr; }  // The planet is about to be replaced
    bool render(const Orbit& orbit, double altitude, const char* capture, engine::Lighting light);

private:
    static constexpr float radius = 10, relief = 3;  // Scene units, height exaggeration
    engine::Engine& app_;
    engine::Mesh mesh_;
    engine::ObjectId object_ = engine::ObjectId::create();
    double meters_           = 1;        // Radius of the real planet
    const World* world_      = nullptr;  // The one that places belong to
    std::vector<Direction> places_;      // Of the cells of the grid
    std::vector<uint32_t> indices_;
};
}  // namespace planet_view
