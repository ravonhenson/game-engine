#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/camera.h"
#include "engine/input.h"
#include "engine/profile.h"
#include "engine/scene.h"

namespace engine {
struct SurfaceVertex {
    Vec3 position, normal;
    float u{}, v{};
};

// Owns the window and its GPU resources. Handles are local to this instance.
class Engine {
public:
    Engine();
    ~Engine();
    // When asset_root is supplied, load_* takes root-relative asset names.
    [[nodiscard]] bool open(int width, int height, const char* title,
                            std::span<const EffectProgram> effects = {},
                            const char* asset_root                 = nullptr);
    // Enable before drawing. GPU times arrive after the next frame fence.
    [[nodiscard]] bool enable_profiling();
    [[nodiscard]] profile::RendererStats stats() const;
    // Returns false on window close. The application chooses its keyboard shortcuts.
    [[nodiscard]] bool poll(Input& input);
    void cancel_close();
    void minimum_size(int width, int height);
    // Each call returns independent draws backed by shared GPU resources.
    // Opaque primitives in first-mesh local coordinates, with glTF materials.
    [[nodiscard]] std::vector<Draw> load_model(const char* path);
    [[nodiscard]] Mesh load_mesh(const char* path);
    // Pass an empty handle to create geometry. Only generated meshes can be replaced.
    [[nodiscard]] bool set_mesh(Mesh& handle, std::span<const SurfaceVertex> vertices,
                                std::span<const uint32_t> indices);
    [[nodiscard]] Texture load_texture(const char* path);
    // Neutral texture for procedural geometry. Released with all other scene assets.
    [[nodiscard]] Texture white_texture();
    // Scene boundary. Wait for queued work, free all loaded assets and invalidate
    // their handles. The window, render targets and built-in resources stay alive.
    [[nodiscard]] bool release_assets();
    // Replace the default surface between frames. Supply trusted SPIR-V for
    // surface.glsl, or an empty path to restore the built-in shader. Keep
    // successful files available for format changes. Failure keeps the old pass.
    [[nodiscard]] bool reload_surface(const std::string& path);
    [[nodiscard]] bool render(const Camera& camera, std::span<const Draw> objects,
                              PointLight light = {}, Lighting lighting = {},
                              const char* capture_png        = nullptr,
                              const InstanceScene& instances = {});

private:
    friend class OverlayRenderer;
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}  // namespace engine
