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
    require(std::isfinite(settings.sky_visibility_start) && settings.sky_visibility_start >= 0,
            "Expected a finite nonnegative sky visibility distance");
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
    auto add = [&](const auto& input) -> Delta& {
        const auto p = input.position, intensity = input.intensity;
        const float range = input.range, radius = input.radius;
        require(finite(p) && positive(intensity) && range >= 0 && std::isfinite(range) &&
                    radius >= 0 && std::isfinite(radius) && input.source_radius >= 0 &&
                    std::isfinite(input.source_radius),
                "Invalid punctual light");
        return locals.emplace_back(Delta{p,
                                         intensity,
                                         {},
                                         range,
                                         radius * radius,
                                         0,
                                         0,
                                         input.source_radius,
                                         false,
                                         input.cast_shadows});
    };
    for (const auto& p : l.points)
        add(p);
    for (const auto& p : l.spots) {
        auto& light = add(p);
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
    const ProbeQuery* shadowQuery{};

    bool blocked(Vec3 origin, Vec3 wi, float end = infinity, Query query = Query::deltaShadow,
                 const Hit* target = nullptr) const {
        ++counts.shadows;
        Hit h;
        return world.intersect({origin, wi}, end, rng, h, query, target, shadowQuery);
    }
    // A local light can be centimeters from a reflective fixture. A random
    // camera path then has a tiny chance of hitting an extremely bright spot.
    // Sample the last surface from the light too. Both techniques need the
    // same attenuation and the same density in solid angle at the eye vertex.
    struct LocalSample {
        Vec3 value;
        float pdf;
        Vec3 endpoint;
    };
    LocalSample local(const Delta& light, const Bsdf& bsdf, const Vec3* eye) const {
        const auto& s  = bsdf.s;
        const auto to  = light.position - s.point;
        const float d2 = length2(to);
        if (d2 <= 0 || (light.range > 0 && d2 >= sq(light.range))) return {};
        const float distance   = std::sqrt(d2);
        auto wi                = to / distance;
        auto endpoint          = light.position;
        float solidAngleWeight = 1;
        if (light.sourceRadius > 0) {
            // Uniform solid angle over an outward-emitting sphere. Its radiance
            // is I / (pi R^2). Dividing by the cone PDF yields the point-light
            // attenuation times 2/(1+cosMax). Avoid 1-cosMax cancellation.
            if (distance <= light.sourceRadius) return {};
            const float sin2 = sq(light.sourceRadius / distance);
            const float c    = std::sqrt(std::max(0.f, 1 - sin2));
            const float u =
                shadowQuery ? uniform(scramble(shadowQuery->key ^ 0xdb4f0b91u)) : rng.next();
            const float v =
                shadowQuery ? uniform(scramble(shadowQuery->key ^ 0x92e15775u)) : rng.next();
            const float h          = u * sin2 / (1 + c);
            const float transverse = h * (2 - h), angle = 2 * pi * v;
            const auto x = unit(cross(std::abs(wi.y) > .98f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}, wi));
            wi           = wi * (1 - h) +
                 (x * std::cos(angle) + cross(wi, x) * std::sin(angle)) * std::sqrt(transverse);
            // Stop on the near side of the sphere. A blocker within or
            // beyond the light cannot shadow the sampled surface.
            endpoint =
                s.point + wi * (distance * (1 - h - std::sqrt(std::max(0.f, sin2 - transverse))));
            solidAngleWeight = 2 / (1 + c);
        }
        const auto f = bsdf.evaluate(wi);
        if (f.pdf <= 0) return {};
        const float cutoff = light.range > 0 ? 1 - sq(d2 / sq(light.range)) : 1;
        float weight       = cutoff / std::max(d2 + light.radius2, .0001f);
        if (light.spot) {
            const float x = dot(-wi, light.axis) - light.outer;
            if (x <= 0) return {};
            weight *= sq(sat(x / std::max(light.inner - light.outer, 1.e-7f)));
        }
        LocalSample sample{f.weighted * light.intensity * (weight * solidAngleWeight), 0, endpoint};
        if (eye && light.sourceRadius == 0 && light.casts) {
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
            const auto delta = sample.endpoint - s.origin();
            if (!light.casts || !blocked(s.origin(), unit(delta), length(delta))) {
                const float w = sample.pdf > 0 ? power(cameraPdf, sample.pdf) : 1;
                result += sample.value * w;
            }
        }
        return result;
    }
    template <class Receiver>
    Vec3 connect(Vec3 target, Vec3 origin, const Hit* start, Receiver evaluate,
                 Vec3* diffuse) const {
        const auto n      = frame.locals.size();
        const auto& light = frame.locals[std::min(size_t(rng.next() * n), n - 1)];
        // This competing technique starts at a single light position. Finite
        // emitters use only the camera-side estimator, with full MIS weight.
        if (light.sourceRadius > 0 || !light.casts) return {};
        const float z = 1 - rng.next() * (light.spot ? 1 - light.outer : 2);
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
            h.object->material.unlit ||
            (start && h.object == start->object && h.triangle == start->triangle))
            return {};
        const Vec3 point = world_point(h), wi = unit(point - target);
        const auto f = evaluate(wi);
        if (f.pdf <= 0) return {};
        const auto surface = shade(h, -wi);
        const auto sample  = local(light, Bsdf(surface, -wi), &target);
        if (!(sample.pdf > 0)) return {};
        const auto delta = point - origin;
        if (blocked(origin, unit(delta), length(delta), Query::visibility, &h)) return {};
        const auto result = f.weighted * sample.value * (power(sample.pdf, f.pdf) / sample.pdf);
        if (diffuse) *diffuse += f.diffuseFraction() * result;
        return result;
    }
    // The optional sky diagnostic uses the same two MIS directions and weights.
    // Test the entire remaining ray, including any blocker behind the skipped
    // interval. Alpha tests use a copy so the beauty path consumes no extra RNG.
    bool distantSky(Vec3 origin, Vec3 wi) const {
        auto copy = rng;
        Hit hit;
        ++counts.shadows;
        return !world.intersect({origin, wi, frame.settings.sky_visibility_start}, infinity, copy,
                                hit, Query::visibility);
    }
    Vec3 sky(const Bsdf& bsdf, Vec3* hidden, Vec3* diffuse, Vec3* distant) const {
        if (frame.sky == 0) return {};
        float pdf{};
        const auto wi = world.environment.choose(rng, pdf);
        const auto f  = bsdf.evaluate(wi);
        if (f.pdf <= 0 || pdf <= 0) return {};
        const bool clear    = distant && distantSky(bsdf.s.origin(), wi);
        const bool occluded = blocked(bsdf.s.origin(), wi, infinity, Query::visibility);
        if (occluded && !hidden) return {};
        const auto value =
            f.weighted * world.environment.sky.sample(wi) * (frame.sky * power(pdf, f.pdf) / pdf);
        if (clear) *distant += f.diffuseFraction() * value;
        if (!occluded) {
            if (diffuse) *diffuse += f.diffuseFraction() * value;
            return value;
        }
        *hidden += value;
        return {};
    }
    template <class Receiver>
    Vec3 meshLight(Vec3 target, Vec3 origin, Receiver evaluate, Vec3* diffuse) const {
        if (world.emitters.empty()) return {};
        const auto& light = world.emitters[world.lights.choose(rng.next())];
        const float u = std::sqrt(rng.next()), v = rng.next();
        const Hit hit{&world.instances[light.object], light.triangle, {0, u * (1 - v), u * v}};
        const Vec3 point = world_point(hit);
        const auto to    = point - target;
        const float d2   = length2(to);
        if (!(d2 > 0)) return {};
        const auto wi = to / std::sqrt(d2);
        const auto f  = evaluate(wi);
        if (f.pdf <= 0) return {};
        const float pdf = world.emitterPdf(hit, d2, wi);
        if (!(pdf > 0)) return {};
        const float a = coverage(hit);
        if (a <= 0) return {};
        const auto delta = point - origin;
        if (blocked(origin, unit(delta), length(delta), Query::visibility, &hit)) return {};
        const auto value = f.weighted * emitted(hit) * (a * power(pdf, f.pdf) / pdf);
        if (diffuse) *diffuse += f.diffuseFraction() * value;
        return value;
    }
};
}  // namespace

ProbeRadiance lightProbeHit(const World& world, const Frame& frame, const Ray& ray, float farT,
                            ProbeQuery query, const ProbeVolume* previous,
                            std::span<const ProbePlacement> placements,
                            const ProbeReprojection* remap) {
    Sampler rng{query.key};
    Hit hit;
    if (!world.intersect(ray, farT, rng, hit, Query::closest, nullptr, &query))
        return {world.environment.sky.sample(ray.direction) * frame.sky, -1};
    ProbeRadiance result{{}, hit.bary.t};
    if (hit.object->material.unlit) return result;
    result.emission = emitted(hit);
    const auto s    = shade(hit, -ray.direction);
    const Bsdf bsdf(s, -ray.direction);
    Counts counts{};
    // A distinct per-triangle sample for secondary visibility, shared by
    // the light sources at this hit. No competing technique requires MIS.
    query.key = scramble(query.key ^ 0x5831d9a1u);
    const Path path{world, frame, rng, counts, &query};
    result.light = path.punctual(bsdf, {}, 0);
    // A normal map near the probe's tangent plane can switch hemispheres
    // on a tiny decode or interpolation difference. Blend the two responses
    // to avoid creating a new specular highlight on an intermediate normal.
    constexpr float band = .025f;
    if (bsdf.nv < band && s.normal != s.geometric) {
        auto face     = s;
        face.normal   = s.geometric;
        const float a = bsdf.nv / band;
        result.light  = mix(path.punctual(Bsdf(face, -ray.direction), {}, 0), result.light,
                            a * a * (3 - 2 * a));
    }
    // This is only the live replay. The camera integrator still traces its
    // own bounces. A prior volume stores irradiance divided by pi already.
    if (previous) {
        const auto reflectance = (one - s.f0) * s.diffuse;
        const auto passive     = [](float x) { return std::clamp(x, 0.f, .96f); };
        const Vec3 receiver{passive(reflectance.x), passive(reflectance.y), passive(reflectance.z)};
        if (peak(receiver) > 0) {
            const auto indirect =
                previous->grid().scrolling()
                    ? previous->lookup_relative(ray.origin, ray.direction * hit.bary.t, s.normal,
                                                s.geometric, placements, remap)
                    : previous->lookup(s.point, s.normal, s.geometric, placements, remap);
            result.light = result.light + receiver * indirect.light.total();
        }
    }
    return result;
}

Sample integrate(const World& world, const Frame& frame, const Ray& camera, float farT,
                 Sampler& rng, Counts& counts, ProbeHit* probe) {
    Path path{world, frame, rng, counts};
    Sample sample{};
    // Each camera path has a single primary scattering event. Its diffuse
    // fraction multiplies all subsequent transport, except the independently
    // sampled primary light connection which has its own direction.
    Vec3 fraction{}, firstConnection{};
    Ray ray         = camera;
    Vec3 throughput = one, previous = camera.origin;
    constexpr float spherePdf = 1 / (4 * pi);
    float pdf                 = probe ? spherePdf : 0;
    // A tiny bright fixture can occupy much less than one probe ray's solid
    // angle. Reuse the light-side MIS strategy for this first segment as well.
    // The receiver now samples a uniform sphere. Apply the cosine at deposit
    // time, since each irradiance texel has its own normal.
    if (probe) {
        auto receiver = [](Vec3& direction) {
            return [&direction](Vec3 wi) {
                direction = wi;
                return Evaluation{one * spherePdf, spherePdf, {}};
            };
        };
        if (frame.settings.bounces && !frame.locals.empty())
            probe->localConnection = path.connect(camera.origin, camera.origin, nullptr,
                                                  receiver(probe->localDirection), nullptr);
        probe->emitterConnection = path.meshLight(camera.origin, camera.origin,
                                                  receiver(probe->emitterDirection), nullptr);
    }
    for (uint32_t depth = 0;; ++depth) {
        // A probe starts at the receiver, one segment farther along the path.
        const uint32_t scattering = depth + uint32_t(probe != nullptr);
        if (depth == 1 && !probe && frame.settings.sky_visibility_start > 0 && frame.sky > 0 &&
            path.distantSky(ray.origin, ray.direction)) {
            const float weight = power(pdf, world.environment.pdf(ray.direction));
            const auto value =
                throughput * world.environment.sky.sample(ray.direction) * (weight * frame.sky);
            sample.distantSky += fraction * value;
        }
        Hit hit;
        ++counts.rays;
        if (!world.intersect(ray, depth ? infinity : farT, rng, hit, Query::closest, nullptr,
                             !depth && probe ? &probe->query : nullptr)) {
            if (frame.sky > 0) {
                const float weight = depth ? power(pdf, world.environment.pdf(ray.direction)) : 1;
                const auto value =
                    throughput * world.environment.sky.sample(ray.direction) * (weight * frame.sky);
                (depth <= 1 ? sample.environment : sample.indirect) += value;
                if (depth == 1) sample.diffuseSky += fraction * value;
            }
            break;
        }
        // Same random directions and PDFs as the production estimate. Restore
        // the blocked first-bounce sky only in a separate IBL diagnostic.
        if (depth == 1 && frame.sky > 0)
            sample.blockedSky += throughput * world.environment.sky.sample(ray.direction) *
                                 (frame.sky * power(pdf, world.environment.pdf(ray.direction)));
        if (!depth) {
            sample.hit = true;
            if (probe) probe->distance = hit.bary.t;
        }
        // Complete the complementary BSDF sample even at the depth limit.
        // A direct-only render includes reflections of the sky and emitters.
        if (hit.object->emitter != none || (!depth && hit.object->material.unlit)) {
            const auto contribution = emitted(hit);
            if (peak(contribution) > 0) {
                const float weight =
                    (depth || probe)
                        ? power(pdf, world.emitterPdf(hit, length2(world_point(hit) - previous),
                                                      ray.direction))
                        : 1;
                const auto value = throughput * contribution * weight;
                if (!depth && probe) {
                    // Unlit surfaces are visible to the camera but do not emit.
                    if (!hit.object->material.unlit) probe->emission = value;
                } else {
                    (depth <= 1 ? sample.direct : sample.indirect) += value;
                    if (!depth) sample.primary += value;
                    if (depth == 1) sample.diffuseEmitters += fraction * value;
                }
            }
        }
        if (scattering > frame.settings.bounces || hit.object->material.unlit) break;
        if (scattering >= 3) {
            const float survive = std::clamp(peak(throughput), .05f, .95f);
            if (rng.next() >= survive) break;
            throughput = throughput / survive;
        }
        const auto s = shade(hit, -ray.direction);
        const Bsdf bsdf(s, -ray.direction);
        const auto delta = path.punctual(bsdf, previous, hit.object->casts ? pdf : 0);
        if (!depth) sample.primary += delta;
        const auto evaluate = [&](Vec3 wi) { return bsdf.evaluate(wi); };
        const auto mesh     = path.meshLight(s.point, s.origin(), evaluate,
                                         depth ? nullptr : &sample.diffuseEmitters);
        (depth ? sample.indirect : sample.direct) += throughput * (delta + mesh);
        (depth ? sample.indirect : sample.environment) +=
            throughput * path.sky(bsdf, depth ? nullptr : &sample.blockedSky,
                                  depth ? nullptr : &sample.diffuseSky,
                                  !depth && !probe && frame.settings.sky_visibility_start > 0
                                      ? &sample.distantSky
                                      : nullptr);
        if (scattering < frame.settings.bounces && !frame.locals.empty()) {
            const auto connected =
                throughput * path.connect(s.point, s.origin(), &hit, evaluate,
                                          depth ? nullptr : &sample.diffuseBounce);
            if (!depth) firstConnection = connected;
            sample.indirect += connected;
        }
        if (scattering == frame.settings.bounces && !frame.sky && world.emitters.empty()) break;
        const auto wi = bsdf.sample(rng);
        const auto f  = bsdf.evaluate(wi);
        if (!(f.pdf > 0)) break;
        if (!depth) fraction = f.diffuseFraction();
        throughput = throughput * (f.weighted / f.pdf);
        if (peak(throughput) <= 0) break;
        pdf      = f.pdf;
        previous = s.point;
        ray      = {s.origin(), wi};
    }
    sample.diffuseBounce += fraction * (sample.indirect - firstConnection);
    return sample;
}
}  // namespace engine::trace::detail
