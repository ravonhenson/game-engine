#include "integrator.h"

namespace engine::trace::detail {
Frame::Frame(const Camera& c, const Lighting& l, const Settings& options)
    : settings(options),
      eye(c.position),
      sun(unit(l.sun_direction)),
      radiance(l.sun_radiance),
      yaw(c.yaw),
      pitch(c.pitch),
      nearPlane(c.nearest),
      farPlane(c.farthest),
      focal(c.focal_length),
      sky(l.environment),
      shadows(l.shadows) {
    require(settings.width && settings.height && settings.width <= 8192 &&
                settings.height <= 8192 && settings.bounces <= 64,
            "Expected dimensions in [1,8192] and at most 64 indirect bounces");
    require(!settings.pixel_grid ||
                (std::has_single_bit(settings.pixel_grid) && settings.pixel_grid <= 8),
            "Expected a 1, 2, 4 or 8 sample grid");
    require(finite(eye) && std::isfinite(yaw) && std::isfinite(pitch) && nearPlane > 0 &&
                farPlane > nearPlane && std::isfinite(farPlane) && focal > 0 &&
                std::isfinite(focal),
            "Invalid reference camera");
    require(!l.effect.slot, "Custom frame effects are unsupported in the path tracer");
    require(std::isfinite(sky) && sky >= 0 && positive(radiance) && finite(l.sun_direction) &&
                (radiance == Vec3{} || length2(sun) > 0) && std::isfinite(l.exposure) &&
                l.exposure >= 0,
            "Invalid reference lighting");
    auto add = [&](Vec3 p, Vec3 intensity, float range, float radius) -> Delta& {
        require(finite(p) && positive(intensity) && range >= 0 && std::isfinite(range) &&
                    radius >= 0 && std::isfinite(radius),
                "Invalid punctual light");
        return locals.emplace_back(Delta{p, intensity, {}, range, radius * radius, 0, 0, false});
    };
    for (const auto& p : l.points)
        add(p.position, p.intensity, p.range, p.radius);
    for (const auto& p : l.spots) {
        auto& light = add(p.position, p.intensity, p.range, p.radius);
        light.spot  = true;
        light.axis  = unit(p.direction);
        require(length2(light.axis) > 0 && p.inner_angle >= 0 && p.outer_angle > p.inner_angle &&
                    p.outer_angle <= pi * .5f,
                "Invalid spotlight cone");
        light.inner = std::cos(p.inner_angle);
        light.outer = std::cos(p.outer_angle);
    }
}
namespace {
float power(float a, float b) {
    if (a <= 0) return 0;
    if (a >= b) return 1 / (1 + sq(b / a));
    const float r = sq(a / b);
    return r / (1 + r);
}
struct Path {
    const World& world;
    const Frame& frame;
    Sampler& rng;
    Counts& counts;

    bool blocked(Vec3 origin, Vec3 wi, float end = infinity, Query query = Query::deltaShadow,
                 const Hit* target = nullptr) const {
        ++counts.shadows;
        Hit h;
        return world.intersect({origin, wi}, end, rng, h, query, target);
    }
    // A local light can be centimeters from a reflective fixture. A random
    // camera path then has a tiny chance of hitting an extremely bright spot.
    // Sample the last surface from the light too. Both techniques need the
    // same attenuation and the same density in solid angle at the eye vertex.
    struct LocalSample {
        Vec3 value;
        float pdf;
    };
    LocalSample local(const Delta& light, const Bsdf& bsdf, const Vec3* eye) const {
        const auto& s  = bsdf.s;
        const auto to  = light.position - s.point;
        const float d2 = length2(to);
        if (d2 <= 0 || (light.range > 0 && d2 >= sq(light.range))) return {};
        const auto wi = to / std::sqrt(d2);
        const auto f  = bsdf.evaluate(wi);
        if (f.pdf <= 0) return {};
        const float cutoff = light.range > 0 ? 1 - sq(d2 / sq(light.range)) : 1;
        float weight       = cutoff / std::max(d2 + light.radius2, .0001f);
        if (light.spot) {
            const float x = dot(-wi, light.axis) - light.outer;
            if (x <= 0) return {};
            weight *= sq(sat(x / std::max(light.inner - light.outer, 1.e-7f)));
        }
        LocalSample sample{f.weighted * light.intensity * weight, 0};
        if (eye) {
            // Choose one light, then a direction within its emission cone.
            // Convert dOmega_light to dA at s, then to dOmega_eye.
            const auto prev   = *eye - s.point;
            const auto facing = dot(s.geometric, unit(prev));
            const auto omega  = 2 * pi * (light.spot ? 1 - light.outer : 2);
            if (facing > 0 && omega > 0)
                sample.pdf = dot(s.geometric, wi) * length2(prev) /
                             (float(frame.locals.size()) * omega * d2 * facing);
        }
        return sample;
    }
    Vec3 punctual(const Bsdf& bsdf, Vec3 previous, float cameraPdf) const {
        const auto& s = bsdf.s;
        Vec3 result{};
        if (peak(frame.radiance) > 0) {
            const auto f = bsdf.evaluate(frame.sun);
            if (f.pdf > 0 && (!frame.shadows || !blocked(s.origin(), frame.sun)))
                result = f.weighted * frame.radiance;
        }
        for (const auto& light : frame.locals) {
            const auto sample = local(light, bsdf, cameraPdf > 0 ? &previous : nullptr);
            if (peak(sample.value) <= 0) continue;
            const auto delta = light.position - s.origin();
            if (!blocked(s.origin(), unit(delta), length(delta))) {
                const float w = sample.pdf > 0 ? power(cameraPdf, sample.pdf) : 1;
                result += sample.value * w;
            }
        }
        return result;
    }
    Vec3 connect(const Bsdf& eye, const Hit& start) const {
        const auto n      = frame.locals.size();
        const auto& light = frame.locals[std::min(size_t(rng.next() * n), n - 1)];
        const float z     = 1 - rng.next() * (light.spot ? 1 - light.outer : 2);
        const float r = std::sqrt(std::max(0.f, 1 - z * z)), phi = 2 * pi * rng.next();
        Vec3 direction{r * std::cos(phi), r * std::sin(phi), z};
        if (light.spot) {
            const Vec3 axis = light.axis;
            const auto t =
                unit(cross(std::abs(axis.y) > .98f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}, axis));
            direction = t * direction.x + cross(axis, t) * direction.y + axis * z;
        }
        Hit h;
        ++counts.rays;
        if (!world.intersect({light.position, direction}, light.range > 0 ? light.range : infinity,
                             rng, h, Query::fromLight) ||
            h.object->material.unlit || (h.object == start.object && h.triangle == start.triangle))
            return {};
        const Vec3 point = world_point(h), wi = unit(point - eye.s.point);
        const auto f = eye.evaluate(wi);
        if (f.pdf <= 0) return {};
        const auto surface = shade(h, -wi);
        const auto sample  = local(light, Bsdf(surface, -wi), &eye.s.point);
        if (!(sample.pdf > 0)) return {};
        const auto delta = point - eye.s.origin();
        if (blocked(eye.s.origin(), unit(delta), length(delta), Query::visibility, &h)) return {};
        return f.weighted * sample.value * (power(sample.pdf, f.pdf) / sample.pdf);
    }
    Vec3 sky(const Bsdf& bsdf, Vec3* hidden) const {
        if (frame.sky == 0) return {};
        float pdf{};
        const auto wi = world.environment.choose(rng, pdf);
        const auto f  = bsdf.evaluate(wi);
        if (f.pdf <= 0 || pdf <= 0) return {};
        const bool occluded = blocked(bsdf.s.origin(), wi, infinity, Query::visibility);
        if (occluded && !hidden) return {};
        const auto value =
            f.weighted * world.environment.sky.sample(wi) * (frame.sky * power(pdf, f.pdf) / pdf);
        if (!occluded) return value;
        *hidden += value;
        return {};
    }
    Vec3 meshLight(const Bsdf& bsdf) const {
        if (world.emitters.empty()) return {};
        const auto& light = world.emitters[world.lights.choose(rng.next())];
        const float u = std::sqrt(rng.next()), v = rng.next();
        const Hit hit{&world.instances[light.object], light.triangle, {0, u * (1 - v), u * v}};
        const Vec3 point = world_point(hit);
        const auto& s    = bsdf.s;
        const auto to    = point - s.point;
        const float d2   = length2(to);
        if (!(d2 > 0)) return {};
        const auto wi = to / std::sqrt(d2);
        const auto f  = bsdf.evaluate(wi);
        if (f.pdf <= 0) return {};
        const float pdf = world.emitterPdf(hit, d2, wi);
        if (!(pdf > 0)) return {};
        const float a = coverage(hit);
        if (a <= 0) return {};
        const auto delta = point - s.origin();
        if (blocked(s.origin(), unit(delta), length(delta), Query::visibility, &hit)) return {};
        return f.weighted * emitted(hit) * (a * power(pdf, f.pdf) / pdf);
    }
};
}  // namespace

Sample integrate(const World& world, const Frame& frame, const Ray& camera, float farT,
                 Sampler& rng, Counts& counts) {
    Path path{world, frame, rng, counts};
    Sample sample{};
    Ray ray         = camera;
    Vec3 throughput = one, previous{};
    float pdf       = 0;
    for (uint32_t depth = 0;; ++depth) {
        Hit hit;
        ++counts.rays;
        if (!world.intersect(ray, depth ? infinity : farT, rng, hit)) {
            if (frame.sky > 0) {
                const float weight = depth ? power(pdf, world.environment.pdf(ray.direction)) : 1;
                (depth <= 1 ? sample.environment : sample.indirect) +=
                    throughput * world.environment.sky.sample(ray.direction) * (weight * frame.sky);
            }
            break;
        }
        // Same random directions and PDFs as the production estimate. Restore
        // the blocked first-bounce sky only in a separate IBL diagnostic.
        if (depth == 1 && frame.sky > 0)
            sample.blockedSky += throughput * world.environment.sky.sample(ray.direction) *
                                 (frame.sky * power(pdf, world.environment.pdf(ray.direction)));
        if (!depth) sample.hit = true;
        // Complete the complementary BSDF sample even at the depth limit.
        // A direct-only render includes reflections of the sky and emitters.
        if (hit.object->emitter != none || (!depth && hit.object->material.unlit)) {
            const auto contribution = emitted(hit);
            if (peak(contribution) > 0) {
                const float weight =
                    depth ? power(pdf, world.emitterPdf(hit, length2(world_point(hit) - previous),
                                                        ray.direction))
                          : 1;
                (depth <= 1 ? sample.direct : sample.indirect) +=
                    throughput * contribution * weight;
            }
        }
        if (depth > frame.settings.bounces || hit.object->material.unlit) break;
        if (depth >= 3) {
            const float survive = std::clamp(peak(throughput), .05f, .95f);
            if (rng.next() >= survive) break;
            throughput = throughput / survive;
        }
        const auto s = shade(hit, -ray.direction);
        const Bsdf bsdf(s, -ray.direction);
        const auto delta = path.punctual(bsdf, previous, hit.object->casts ? pdf : 0);
        const auto mesh  = path.meshLight(bsdf);
        (depth ? sample.indirect : sample.direct) += throughput * (delta + mesh);
        (depth ? sample.indirect : sample.environment) +=
            throughput * path.sky(bsdf, depth ? nullptr : &sample.blockedSky);
        if (depth < frame.settings.bounces && !frame.locals.empty())
            sample.indirect += throughput * path.connect(bsdf, hit);
        if (depth == frame.settings.bounces && !frame.sky && world.emitters.empty()) break;
        const auto wi = bsdf.sample(rng);
        const auto f  = bsdf.evaluate(wi);
        if (!(f.pdf > 0)) break;
        throughput = throughput * (f.weighted / f.pdf);
        if (peak(throughput) <= 0) break;
        pdf      = f.pdf;
        previous = s.point;
        ray      = {s.origin(), wi};
    }
    return sample;
}
}  // namespace engine::trace::detail
