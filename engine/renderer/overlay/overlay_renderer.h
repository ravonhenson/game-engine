#pragma once

struct ImGuiContext;
struct ImDrawData;

namespace engine {
class Engine;

// The renderer consumes one UI frame after tone mapping. Keep the context alive
// until the renderer detaches and all submissions using its textures have finished.
class OverlayRenderer {
public:
    OverlayRenderer(Engine& app, ImGuiContext* context);
    ~OverlayRenderer();
    OverlayRenderer(const OverlayRenderer&)            = delete;
    OverlayRenderer& operator=(const OverlayRenderer&) = delete;

    void begin();
    void submit(ImDrawData* draws) { pending_ = draws; }

private:
    Engine& app_;
    ImGuiContext* context_;
    ImDrawData* pending_{};
};
}  // namespace engine
