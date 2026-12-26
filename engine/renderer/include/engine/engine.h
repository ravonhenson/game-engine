#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/camera.h"
#include "engine/input.h"
#include "engine/math.h"
#include "engine/profile.h"
#include "engine/visibility.h"

namespace engine {

// Slot zero is the built-in PBR surface and tone mapper. Application slots
// start at one in the order supplied to open() and last for the whole session.
struct EffectId {
    uint32_t slot                          = 0;
    bool operator==(const EffectId&) const = default;
};
struct EffectProgram {
    // Compiled fragment shaders. An omitted stage uses the engine default.
    std::string surface, resolve;
    // A non-color intermediate requires both stages and applies to the full frame.
    bool packed = false;
};
using EffectParameters = std::array<std::array<float, 4>, 8>;

struct Lighting {
    Vec3 sun_direction{-.6f, 1.f, .45f};
    Vec3 sun_radiance{3.8f, 3.25f, 2.65f};
    float environment = 1, exposure = 1;
    bool shadows = true;
    EffectId effect{};
    EffectParameters parameters{};
    float shadow_extent = 13;  // world units on each side of the shadow map center
};
struct PointLight {
    Vec3 position;
    Vec3 intensity;
};
// Borrowed handles. The generation identifies the engine and its current asset cache.
struct Mesh {
    uint32_t id = 0, generation = 0;
    bool operator==(const Mesh&) const = default;
};
struct Texture {
    uint32_t id = 0, generation = 0;
    bool operator==(const Texture&) const = default;
};
struct Material {
    Texture texture;
    Vec3 tint{1, 1, 1};
    float tiling   = 1;
    float emission = 0;
    float metallic = 0, roughness = .65f;
    float normal_scale = 1, occlusion_strength = 1;
    // Unset inherits the frame surface. An override changes only this draw.
    std::optional<EffectId> effect{};
    Vec3 parameters{};
};
struct Draw {
    Mesh mesh;
    Material material;
    Vec3 position;
    Vec3 scale{1, 1, 1};
    float yaw = 0;
};

// Instances reference shared mesh/material pairs and frames of one joint palette.
struct Instance {
    Vec3 position;
    float yaw      = 0;
    uint32_t model = 0, pose = 0;
    float scale       = 1;
    uint32_t reserved = 0;
};
struct InstanceModel {
    Draw near_mesh, far_mesh;
    float center_y, radius, lod_distance;
};
enum class Submission { Individual, Instanced, Indirect, GpuCull, GpuOcclusion };
struct InstanceScene {
    std::span<const InstanceModel> models{};
    std::span<const Instance> instances{};
    std::span<const Mat4> poses{};  // pose-major skinning matrices, rigid joint per vertex
    uint32_t joints       = 0;      // zero disables skinning
    Submission submission = Submission::Instanced;
    std::span<const Occluder> occluders{};
};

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
