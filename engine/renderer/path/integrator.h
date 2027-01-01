#pragma once
#include "world.h"

namespace engine::trace::detail {
struct Delta {
    Vec3 position, intensity, axis;
    float range, radius2, inner, outer, sourceRadius;
    bool spot, casts;
    bool operator==(const Delta&) const = default;
};
struct Frame {
    Settings settings;
    Vec3 eye, sun, radiance;
    float yaw, pitch, nearPlane, farPlane, focal, sky;
    bool shadows;
    std::vector<Delta> locals;
    Frame(const Camera& camera, const Lighting& lighting, const Settings& options);
    bool operator==(const Frame&) const = default;
};

struct Evaluation {
    Vec3 weighted;  // f(wo, wi) * max(dot(N,wi),0)
    float pdf;      // Full diffuse and specular mixture per steradian.
    Vec3 diffuse;   // Diffuse part of weighted, using the same directions and MIS weights.
    Vec3 diffuseFraction() const {
        return {weighted.x > 0 ? diffuse.x / weighted.x : 0,
                weighted.y > 0 ? diffuse.y / weighted.y : 0,
                weighted.z > 0 ? diffuse.z / weighted.z : 0};
    }
};
struct Bsdf {
    const Surface& s;
    Vec3 view, tangent, bitangent;
    float alpha, nv, mask, specular;
    Bsdf(const Surface& surface, Vec3 v);
    Evaluation evaluate(Vec3 wi) const;
    Vec3 sample(Sampler& rng) const;
};

ProbePlacement placeProbe(const World&, Vec3 center, float spacing, uint8_t mask);
std::vector<ProbePlacement> placeProbes(const World&, unsigned workers, const ProbeRaySettings&);
std::vector<ProbeRayHit> traceProbes(const World&, unsigned workers, const ProbeRaySettings&,
                                     std::span<const Vec3>, std::span<const ProbePlacement>);
std::vector<ProbeRadiance> lightProbes(const World&, unsigned workers, const ProbeRaySettings&,
                                       const Lighting&, std::span<const Vec3>, PointLight primary,
                                       const ProbeVolume* previous,
                                       std::span<const ProbePlacement> placements,
                                       const ProbeChanges& changes);
ProbeRadiance lightProbeHit(const World&, const Frame&, const Ray&, float farT, ProbeQuery,
                            const ProbeVolume* previous, std::span<const ProbePlacement> placements,
                            const ProbeReprojection* remap);
struct ProbeHit {
    ProbeQuery query{};
    float distance = infinity;
    Vec3 emission{};  // Along the uniform probe ray.
    Vec3 localDirection{}, localConnection{};
    Vec3 emitterDirection{}, emitterConnection{};
};
std::shared_ptr<const ProbeVolume> fill(const World& world, unsigned workers, const ProbeGrid& grid,
                                        const Lighting& lighting, const ProbeSettings& settings);
Sample integrate(const World& world, const Frame& frame, const Ray& camera, float farT,
                 Sampler& rng, Counts& counts, ProbeHit* probe = nullptr);
}  // namespace engine::trace::detail
