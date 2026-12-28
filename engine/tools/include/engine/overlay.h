#pragma once
#include <imgui.h>

#include <memory>
#include <optional>

#include "engine/engine.h"

namespace engine {
class OverlayRenderer;
// Owned by the application. Construct after opening the engine and destroy before it.
// Draw panels between begin and end, then call Engine::render as usual.
class Overlay {
public:
    explicit Overlay(Engine& app);
    ~Overlay();
    Overlay(const Overlay&)            = delete;
    Overlay& operator=(const Overlay&) = delete;
    void begin(const Input& input, float seconds);
    bool wants_keyboard() const;
    bool wants_mouse() const;
    void end();

private:
    std::unique_ptr<ImGuiContext, decltype(&ImGui::DestroyContext)> context_{nullptr,
                                                                             ImGui::DestroyContext};
    std::unique_ptr<OverlayRenderer> renderer_;
};

// World-space annotations in logical window points, drawn behind controls.
struct DebugView {
    Camera camera;
    ImVec2 size = ImGui::GetIO().DisplaySize;
    std::optional<ImVec2> project(Vec3 world) const;
    Vec3 direction(ImVec2 pixel) const;
    void line(Vec3 a, Vec3 b, ImU32 color, float width = 1.5f) const;
    void box(Vec3 low, Vec3 high, ImU32 color) const;
    void box(const Mat4& transform, ImU32 color) const;
    void sphere(Vec3 center, float radius, ImU32 color) const;
    void label(Vec3 anchor, const char* text, ImU32 color) const;
};
}  // namespace engine
