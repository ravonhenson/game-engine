#pragma once
#include "engine/overlay.h"
#include "island/world.h"

namespace island {
enum class SaveStatus { clean, editing, saved, failed };

class Tools {
public:
    explicit Tools(World& w);
    // Returns true when the user explicitly requests a save.
    bool update(const engine::DebugView& view, const engine::Input& input, float dt,
                SaveStatus status);

private:
    enum class Mode { select, raise, lower, start, timber, stone };
    enum class Drag { none, plane, x, z };
    World& world_;
    unsigned selected_ = 2;
    Mode mode_         = Mode::select;
    Drag drag_         = Drag::none;
    Vec3 offset_;
    float brush_ = 2.f;
    bool boxes_ = false, paths_ = true, visible_ = true;
    const Site* selected() const;
    bool panels(const engine::DebugView& view, SaveStatus status);
    void interact(const engine::DebugView& view, float dt);
    void draw(const engine::DebugView& view);
};
}  // namespace island
