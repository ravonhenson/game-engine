#pragma once

#include "engine/overlay.h"
#include "picking.h"

namespace editor {
enum class Tool { move, rotate, scale };

class Viewport {
public:
    explicit Viewport(const std::filesystem::path& assets) : picking_(assets) {}
    engine::Camera eye;
    Tool tool       = Tool::move;
    bool guides     = true;
    bool snap       = false;
    float move_step = .5f, rotate_step = 15, scale_step = .25f;
    engine::project::Id selected = 0;

    void navigate(const engine::Input&, float seconds, const engine::project::Scene&);
    // Returns a new transform while dragging. The document owns the transaction.
    std::optional<engine::project::Pose> interact(const engine::project::Scene&, bool blocked);
    void draw(const engine::project::Scene&, const engine::project::Hierarchy&);
    bool dragging() const { return axis_ >= 0; }
    void cancel() { axis_ = -1; }
    void refresh() { picking_.clear(); }

private:
    Picking picking_;
    int axis_ = -1;
    engine::project::Pose start_;
    engine::Vec3 world_start_{};
    engine::Mat4 parent_inverse_{};
    ImVec2 mouse_{}, direction_{};
};
}  // namespace editor
