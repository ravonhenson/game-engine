#pragma once
#include <string>

#include "engine/interaction.h"
#include "engine/overlay.h"
#include "generator.h"
#include "view.h"
#include "walk.h"

namespace planet_view {
class Panel {
public:
    Panel();
    enum class Edit { none, level, shelter, remove, save, load, visit, dig, extend, fill, explore };
    std::string status;
    struct Request {
        Edit edit     = Edit::none;
        bool generate = false, repaint = false, walk = false;
    };
    // Draws the controls and selection. Null while the first planet is on its way.
    Request update(const engine::DebugView& view, const engine::Input& input, const Viewer& eye,
                   const World* world, const Generator& generator, bool preparing);
    // Replaces the controls while on foot.
    void walking(const engine::DebugView& view, const Planet& planet, const Walk& walk) const;
    void random_seed();
    void hide() { visible_ = false; }
    Direction place() const { return place_; }  // Selected by a click
    void forget() {
        cell_     = -1;
        selected_ = 0;
        hit_.reset();
        blocked_.clear();
    }
    void refresh(const World& world);
    const engine::planet::Foundation* pad(const Planet& planet) const;

    int seed = 37, plates = 16;
    float land  = 40;
    Layer layer = Layer::world;
    bool clouds = true;
    float wind  = 1;

private:
    void select(const engine::DebugView& view, const engine::Input& input, const Viewer& eye,
                const World& world);
    void outline(const engine::DebugView& view, const Viewer& eye, const World& world) const;
    void inspector(const engine::DebugView& view, const Planet& planet, const Grid& grid) const;

    // Gameplay hexes are the first cells of the finer simulation grid.
    std::unique_ptr<Grid> hexes_;
    std::int32_t cell_ = -1, hex_ = -1;
    std::optional<engine::planet::Hit> hit_;
    std::uint64_t selected_ = 0;
    std::string blocked_;
    Direction place_;  // Where the click landed
    float moved_  = 0;
    bool visible_ = true, pressed_ = false;
};
}  // namespace planet_view
