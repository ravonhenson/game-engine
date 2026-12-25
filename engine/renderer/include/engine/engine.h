#pragma once
#include <cstdint>
#include <memory>
#include <span>

#include "engine/input.h"
#include "engine/math.h"
#include "engine/profile.h"

namespace engine {

struct Camera {
    Vec3 position;
    float yaw = 0, pitch = 0;  // radians, zero looks down -Z
};
struct PointLight {
    Vec3 position;
    Vec3 intensity;
};
struct Mesh {
    uint32_t id = 0;
};
struct Texture {
    uint32_t id = 0;
};
struct Material {
    Texture texture;
    Vec3 tint{1, 1, 1};
    float tiling   = 1;
    float emission = 0;
};
struct Draw {
    Mesh mesh;
    Material material;
    Vec3 position;
    Vec3 scale{1, 1, 1};
    float yaw = 0;
};

// Owns the window and its GPU resources. Handles are local to this instance.
class Engine {
public:
    Engine();
    ~Engine();
    [[nodiscard]] bool open(int width, int height, const char* title);
    // Enable before drawing. GPU times arrive after the next frame fence.
    [[nodiscard]] bool enable_profiling();
    [[nodiscard]] profile::RendererStats stats() const;
    [[nodiscard]] bool poll(Input& input);
    [[nodiscard]] Mesh load_mesh(const char* path);
    [[nodiscard]] Texture load_texture(const char* path);
    [[nodiscard]] bool render(const Camera& camera, std::span<const Draw> objects,
                              PointLight light = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}  // namespace engine
