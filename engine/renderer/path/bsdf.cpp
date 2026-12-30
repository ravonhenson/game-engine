#include "integrator.h"

namespace engine::trace::detail {
namespace {
float smith(float n, float a2) {
    return 2 * n / (n + std::sqrt(a2 + (1 - a2) * n * n));
}
Vec3 schlick(Vec3 f0, float cosine) {
    float x = 1 - sat(cosine);
    return f0 + (one - f0) * (sq(sq(x)) * x);
}
}  // namespace
Bsdf::Bsdf(const Surface& surface, Vec3 v) : s(surface), view(v) {
    const auto n     = s.normal;
    tangent          = unit(cross(std::abs(n.y) > .98f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}, n));
    bitangent        = cross(n, tangent);
    alpha            = sq(s.roughness);
    nv               = std::max(dot(n, v), 1.e-6f);
    mask             = smith(nv, sq(alpha));
    const float spec = luminance(schlick(s.f0, nv)), diff = luminance(s.diffuse);
    specular = diff == 0 ? 1.f : std::clamp(spec / (spec + diff), .1f, .9f);
}

Evaluation Bsdf::evaluate(Vec3 wi) const {
    const float nl = dot(s.normal, wi);
    if (nl <= 0 || dot(s.geometric, wi) <= 0) return {};
    const auto h   = unit(wi + view);
    const float nh = sat(dot(s.normal, h)), a2 = sq(alpha);
    const float d      = sq(nh) * a2 + (1 - sq(nh));
    const float D      = a2 / (pi * d * d);
    const auto fresnel = schlick(s.f0, dot(view, h));
    // A GGX visible-normal sample has density D*G1(v)*(v.h)/(n.v).
    // Reflection's 1/(4*v.h) Jacobian cancels the half-vector cosine.
    const float reflected = D * mask / (4 * nv);
    const auto diffuse    = (one - fresnel) * s.diffuse * (nl / pi);
    const auto f          = diffuse + fresnel * (reflected * smith(nl, a2));
    return {f, (1 - specular) * (nl / pi) + specular * reflected, diffuse};
}

Vec3 Bsdf::sample(Sampler& rng) const {
    const float r = std::sqrt(rng.next()), phi = 2 * pi * rng.next();
    const float x = r * std::cos(phi), y = r * std::sin(phi);
    if (rng.next() >= specular)
        return tangent * x + bitangent * y + s.normal * std::sqrt(std::max(0.f, 1 - r * r));

    // Stretch the view to an isotropic hemisphere, sample its projected
    // visible disk, then unstretch the chosen normal (Heitz GGX VNDF).
    const Vec3 v = unit({alpha * dot(view, tangent), alpha * dot(view, bitangent), nv});
    const Vec3 t = unit({-v.y, v.x, 0}, {1, 0, 0}), b = cross(v, t);
    const float s1 = .5f * (1 + v.z), p = (1 - s1) * std::sqrt(std::max(0.f, 1 - x * x)) + s1 * y;
    const Vec3 h = t * x + b * p + v * std::sqrt(std::max(0.f, 1 - x * x - p * p));
    const Vec3 normal =
        unit(tangent * (alpha * h.x) + bitangent * (alpha * h.y) + s.normal * std::max(0.f, h.z),
             s.normal);
    return normal * (2 * dot(view, normal)) - view;
}
}  // namespace engine::trace::detail
