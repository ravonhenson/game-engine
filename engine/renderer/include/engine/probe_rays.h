#pragma once

#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include "engine/probe_volume.h"
#include "engine/scene.h"

namespace engine {
struct ProbeRaySettings {
    static constexpr uint32_t rays_per_probe = 64;
    // Rotate one identical basis on both paths. Large Fibonacci azimuths can
    // otherwise produce different directions across CPU and shader trig intrinsics.
    static const std::array<Vec3, rays_per_probe>& basis() {
        static const auto sphere = [] {
            std::array<Vec3, rays_per_probe> d{};
            for (uint32_t i = 0; i < rays_per_probe; ++i) {
                const float z = 1 - 2 * (i + .5f) / rays_per_probe, r = std::sqrt(1 - z * z),
                            a = 2.39996323f * i;
                d[i]          = {r * std::cos(a), r * std::sin(a), z};
            }
            return d;
        }();
        return sphere;
    }
    ProbeGrid grid{};
    uint32_t seed = 1, pass = 0;  // pass selects a fresh rotation. Zero is the first CPU fill.
    float max_distance = std::numeric_limits<float>::max();
    uint8_t mask       = 0xff;  // Intersect an object only when (mask & draw.ray_mask) != 0.
    // Each pass can rotate the same sampling sequence without changing the volume.
    bool compatible(const ProbeRaySettings& other) const {
        return grid == other.grid && mask == other.mask && seed == other.seed &&
               max_distance == other.max_distance;
    }
};

// Same layout as the compute output. Probe-major, then lane within the probe.
// A miss has negative distance and invalid indices. The normal faces the ray origin.
// Draw and primitive indices refer to source order, never BVH or visible-list order.
struct alignas(16) ProbeRayHit {
    Vec3 normal{};
    float distance      = -1;
    uint32_t draw_index = UINT32_MAX, primitive = UINT32_MAX;
    ObjectId object_id{};
    MaterialId material_id{};
    float u{}, v{};                 // Barycentric weights of triangle vertices 1 and 2.
    uint32_t front_face{}, mask{};  // Original world winding and the object's ray mask.
    bool hit() const { return distance >= 0; }
    bool operator==(const ProbeRayHit&) const = default;
};

struct ProbeRayCapture {
    std::vector<ProbeRayHit> hits;
    // Exact normalized input to each GPU query, for independent CPU replay.
    std::vector<Vec3> directions;
};
// Radiance reaching the probe along one ray, before convolution and blending.
// A negative distance denotes sky. On a hit, light is reflected sunlight and
// local light, plus reflected diffuse probe light when feedback has a prior volume.
// The surface's own radiance is kept separate from that reflection.
struct alignas(16) ProbeRadiance {
    Vec3 light{};
    float distance = -1;
    Vec3 emission{};
    float padding{};
    bool operator==(const ProbeRadiance&) const = default;
};
struct ProbeUpdateCapture {
    std::vector<ProbeRadiance> rays;
    std::shared_ptr<const ProbeVolume> volume;  // After blending, as used for this frame.
};
struct ProbeUpdate {
    static constexpr float history_weight = .97f;
    bool reset_history{};            // First observation of a new scene on the same grid.
    ProbeUpdateCapture* readback{};  // Optional synchronous diagnostics only.
    // Disable for first-hit lighting with the same temporal blend. Switching starts fresh.
    bool feedback = true;
};
struct ProbeRayRequest {
    ProbeRaySettings settings;
    // Null keeps the results on the GPU. Diagnostic readback waits for this submission.
    ProbeRayCapture* readback{};
    // Null traces intersections only. An update lights them and supplies the
    // live volume to the current frame. Do not also supply Lighting::probes.
    const ProbeUpdate* update{};
};
}  // namespace engine
