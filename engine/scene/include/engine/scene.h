#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "engine/alpha.h"
#include "engine/transform.h"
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

struct PointLight {
    Vec3 position, intensity;
    float range{};  // zero for no distance cutoff
};

struct Lighting {
    Vec3 sun_direction{-.6f, 1.f, .45f};
    Vec3 sun_radiance{3.8f, 3.25f, 2.65f};
    float environment = 1, exposure = 1;
    bool shadows = true;
    EffectId effect{};
    EffectParameters parameters{};
    float shadow_extent   = 13;     // world units on each side of the shadow map center
    bool cascaded_shadows = false;  // Two camera-relative splits and a world-space outer split.
    bool antialiasing     = true;   // Smooth scene edges before the overlay.
    // Borrowed through render(). The built-in forward pass uses inverse square
    // falloff for glTF lights in addition to the legacy single light.
    static constexpr size_t max_points = 16;
    std::span<const PointLight> points{};
    // Reject ordinary meshes outside each light tile. Disable for reference captures.
    bool cull_shadow_casters = true;
    Vec3 shadow_center{0, 2, 0};  // Center of the single map or outer cascade.
    uint32_t shadow_passes() const { return shadows ? (cascaded_shadows ? 3u : 1u) : 0u; }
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
    // Imported glTF colors are linear. Emissive RGB is independent of the base tint.
    Vec3 emissive{};
    bool vertex_colors = false, unlit = false;
    Alpha alpha{};
};
struct Draw {
    Mesh mesh;
    Material material;
    Vec3 position;
    Vec3 scale{1, 1, 1};
    float yaw = 0;
    std::optional<Quaternion> rotation{};  // Full 3D orientation, overrides yaw when supplied.
    bool cast_shadows = true;
    // A composed hierarchy may include shear that a single orientation and scale cannot express.
    std::optional<Mat4> world_matrix{};

    Mat4 matrix() const {
        if (world_matrix) return *world_matrix;
        return rotation ? model_matrix({position, *rotation, scale})
                        : model_matrix(position, scale, yaw);
    }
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
    std::span<const Mat4> poses{};  // Pose-major matrices in mesh palette order.
    uint32_t joints       = 0;      // zero disables skinning
    Submission submission = Submission::Instanced;
    std::span<const Occluder> occluders{};
};
}  // namespace engine
