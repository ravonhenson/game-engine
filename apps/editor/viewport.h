#pragma once
#include "engine/overlay.h"
#include "engine/project.h"

namespace editor {
enum class Tool { move, rotate, scale };

class Viewport {
public:
    engine::Camera eye;
    Tool tool                    = Tool::move;
    bool guides                  = true;
    engine::project::Id selected = 0;

    void navigate(const engine::Input&, float seconds, const engine::project::Scene&);
    // Returns a new transform while dragging. The document owns the transaction.
    std::optional<engine::project::Pose> interact(const engine::project::Scene&, bool blocked);
    void draw(const engine::project::Scene&) const;
    bool dragging() const { return axis_ >= 0; }
    void cancel() { axis_ = -1; }

private:
    int axis_ = -1;
    engine::project::Pose start_;
    ImVec2 mouse_{}, direction_{};
};
}  // namespace editor
