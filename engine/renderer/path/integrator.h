#pragma once
#include "world.h"

namespace engine::trace::detail {
struct Delta {
    Vec3 position, intensity, axis;
    float range, radius2, inner, outer;
    bool spot;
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
};
struct Bsdf {
    const Surface& s;
    Vec3 view, tangent, bitangent;
    float alpha, nv, mask, specular;
    Bsdf(const Surface& surface, Vec3 v);
    Evaluation evaluate(Vec3 wi) const;
    Vec3 sample(Sampler& rng) const;
};

Sample integrate(const World& world, const Frame& frame, const Ray& camera, float farT,
                 Sampler& rng, Counts& counts);
}  // namespace engine::trace::detail
