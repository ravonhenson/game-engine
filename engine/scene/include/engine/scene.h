#pragma once

#include <array>
#include <atomic>
#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

#include "engine/alpha.h"
#include "engine/transform.h"
#include "engine/visibility.h"

namespace engine {
// Zero is anonymous. Applications may supply persistent keys in the low half
// (for example an entity ID). Generated IDs use the high half, never a draw index.
template <class Tag>
struct SceneId {
    uint32_t value{};
    constexpr explicit operator bool() const { return value != 0; }
    constexpr auto operator<=>(const SceneId&) const = default;
    static SceneId create() {
        static std::atomic<uint64_t> next{uint64_t{1} << 31};
        const auto id = next.fetch_add(1, std::memory_order_relaxed);
        if (id > UINT32_MAX) throw std::overflow_error("scene ID space exhausted");
        return {static_cast<uint32_t>(id)};
    }
};
using ObjectId   = SceneId<struct ObjectTag>;
using GeometryId = SceneId<struct GeometryTag>;
using MaterialId = SceneId<struct MaterialTag>;
using LightId    = SceneId<struct LightTag>;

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
    // Expose the previous submitted scene image to this program's resolve shader.
    bool history = false;
    // Opt in to the PBR convention. On glowing materials flag bit 3 marks
    // materialParams as emissive RGB instead of app-specific parameters.
    bool emissive_parameters = false;
};
using EffectParameters = std::array<std::array<float, 4>, 8>;

struct PointLight {
    Vec3 position, intensity;
    float range{};  // zero for no distance cutoff
    LightId light_id{};
    // Optional softening, attenuation uses 1 / (distance^2 + radius^2).
    // Zero uses inverse-square in Lighting::points and the legacy unit
    // radius for the separate primary light passed directly to render().
    float radius{};
    // World-space radius of a spherical emitter. Zero is a point source.
    // Independent of range and the attenuation softening above.
    float source_radius{};
    bool cast_shadows                        = true;
    bool operator==(const PointLight&) const = default;
};

// Direction points away from the source. Cone half-angles are in radians.
struct SpotLight {
    Vec3 position, intensity;
    float range{};
    Vec3 direction{0, 0, -1};
    float inner_angle = 0, outer_angle = .78539816f;
    LightId light_id{};
    float radius{};
    // World-space radius of a spherical emitter. Zero is a point source.
    // Independent of range and the attenuation softening above.
    float source_radius{};
    bool cast_shadows                       = true;
    bool operator==(const SpotLight&) const = default;
};

enum class LocalShadowFilter { off, hard, pcf, soft };
struct LocalShadowSettings {
    // Opt in independently of sun shadows and hardware ray queries.
    LocalShadowFilter filter = LocalShadowFilter::off;
    uint32_t tile_size       = 512;   // 128, 256 or 512 texels per face, 8 x 8 tiles.
    uint32_t max_updates     = 4;     // 1..4 dirty lights per frame. All faces update together.
    uint32_t samples         = 24;    // 4..64 filter taps for finite sources.
    float near_plane         = .01f;  // In world units from each light.
    float bias               = .35f;  // Depth bias in projected texels.
    bool operator==(const LocalShadowSettings&) const = default;
};

// "all" shares the prepass with clustered rendering for reference comparisons.
// "single_pass" evaluates every light with the original depth-writing pass.
enum class LightMode { automatic, clustered, all, single_pass };

// Automatic keeps the original submission modes for small workloads.
// Reference disables visibility rejection but preserves LOD and draw order.
enum class GeometryMode { automatic, legacy, reference, gpu, hiz, predict };

// Reference is an offline display-linear average over a fixed pose. Keep
// all inputs fixed for a complete grid. Reset history between scene edits.
inline constexpr uint32_t temporal_reference_grid = 8;
enum class TemporalView { color, motion, rejection, weight, reference };

class ProbeVolume;
struct ProbeRayRequest;
// Contribution views bypass artistic shading in the built-in PBR surface.
enum class LightingView : uint32_t {
    beauty,
    direct,
    diffuse_sky,
    diffuse_bounce,
    diffuse_emitters,
    reflected_specular,
    probe_coverage,
    probe_levels,  // Color-coded fine-to-coarse blend, black outside the volume.
    reflected_sky  // Environment reflection after occlusion, without reflected scene light.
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
    // Borrowed through render(). Range zero is unbounded for both light types.
    std::span<const PointLight> points{};
    // Reject casters independently in each light tile. Disable for reference captures.
    bool cull_shadow_casters = true;
    Vec3 shadow_center{0, 2, 0};  // Center of the single map or outer cascade.
    LightId sun_id{};
    std::span<const SpotLight> spots{};
    LightMode light_mode = LightMode::automatic;
    // antialiasing is the master switch. Spatial AA remains available without history.
    bool temporal_aa           = false;
    TemporalView temporal_view = TemporalView::color;
    float render_scale = 1;  // [0.5, 1] of the output size. UI and temporal history stay native.
    bool reactive_sky  = false;  // Procedural background with no stable world direction.
    // Optional history confidence in a custom resolve's alpha (0 rejects, 1 trusts).
    bool resolve_confidence = false;
    GeometryMode geometry   = GeometryMode::automatic;
    // Optional static, scene-linear indirect light. Reuse this snapshot until the next fill.
    std::shared_ptr<const ProbeVolume> probes{};
    LightingView lighting_view = LightingView::beauty;
    // Borrowed through render(). Trace only, or update a live volume instead of probes.
    const ProbeRayRequest* probe_rays{};
    LocalShadowSettings local_shadows{};
    uint32_t shadow_passes() const { return shadows ? (cascaded_shadows ? 3u : 1u) : 0u; }
};

// Borrowed handles. The generation identifies the engine and its current asset cache.
struct Mesh {
    uint32_t id = 0, generation = 0;
    GeometryId geometry_id{};  // Stable through edits, fresh on storage-slot reuse.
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
    MaterialId material_id{};
};
struct Motion {
    bool reset    = false;  // Teleport, topology change or other discontinuity this submission.
    bool reactive = false;  // Shading with no correspondence, such as animated transparency.
    // Optional previous submitted local position per vertex, borrowed through render().
    // Supply for deforming meshes with stable topology. Skinning is tracked separately.
    std::span<const Vec3> previous_positions{};
};
// Optional replacement in the same local coordinate system. The switch is
// measured from the camera to the transformed center of the primary mesh.
struct DrawLod {
    Mesh mesh;
    float distance;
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

    ObjectId object_id{};
    Motion motion{};
    std::optional<DrawLod> lod{};  // Ordinary draws only. Instances use InstanceModel.

    uint8_t ray_mask = 0xff;  // Probe visibility, independent of camera and shadow visibility.
    // Custom vertex formats can use normal attributes as payload. Use the
    // triangle normal for ray hit lighting in that case.
    bool ray_face_normal = false;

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
    float scale = 1;
    ObjectId object_id{};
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
    std::span<const ObjectId>
        reset_motion{};  // Discontinuous instances, keyed independently of order.
};
}  // namespace engine
