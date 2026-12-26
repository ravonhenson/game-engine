#pragma once

#include <memory>
#include <span>
#include <vector>

#include "engine/camera.h"
#include "engine/input.h"
#include "engine/profile.h"
#include "engine/scene.h"

namespace engine {
// Owns the window and its GPU resources. Handles are local to this instance.
class Engine {
public:
    Engine();
    ~Engine();
    [[nodiscard]] bool open(int width, int height, const char* title,
                            std::span<const EffectProgram> effects = {});
    // Enable before drawing. GPU times arrive after the next frame fence.
    [[nodiscard]] bool enable_profiling();
    [[nodiscard]] profile::RendererStats stats() const;
    // Returns false on window close. The application chooses its keyboard shortcuts.
    [[nodiscard]] bool poll(Input& input);
    // Each call returns independent draws backed by shared GPU resources.
    // Opaque primitives in first-mesh local coordinates, with glTF materials.
    [[nodiscard]] std::vector<Draw> load_model(const char* path);
    [[nodiscard]] Mesh load_mesh(const char* path);
    [[nodiscard]] Texture load_texture(const char* path);
    // Scene boundary. Wait for queued work, free all loaded assets and invalidate
    // their handles. The window, render targets and built-in resources stay alive.
    [[nodiscard]] bool release_assets();
    [[nodiscard]] bool render(const Camera& camera, std::span<const Draw> objects,
                              PointLight light = {}, Lighting lighting = {},
                              const char* capture_png        = nullptr,
                              const InstanceScene& instances = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}  // namespace engine
