#include <atomic>
#include <thread>

#include "integrator.h"

namespace engine::trace::detail {
namespace {
constexpr uint32_t rays = ProbeSettings::rays_per_probe;
template <uint32_t Side>
auto directions() {
    std::array<Vec3, Side * Side> d{};
    for (uint32_t i = 0; i < d.size(); ++i)
        d[i] = ProbeVolume::direction(i, Side);
    return d;
}
struct Directions {
    const std::array<Vec3, rays>& sphere = ProbeRaySettings::basis();
    const std::array<Vec3, Probe::light_side * Probe::light_side> light =
        directions<Probe::light_side>();
    const std::array<Vec3, Probe::distance_side * Probe::distance_side> distance =
        directions<Probe::distance_side>();
};

struct Rotation {
    Vec3 x, y, z;
    explicit Rotation(uint32_t key) {
        Sampler rng{key};
        const float h = 2 * rng.next() - 1, r = std::sqrt(1 - h * h), phi = 2 * pi * rng.next();
        const float turn = 2 * pi * rng.next();
        z                = {r * std::cos(phi), r * std::sin(phi), h};
        const Vec3 t     = {-std::sin(phi), std::cos(phi), 0};
        x                = t * std::cos(turn) + cross(z, t) * std::sin(turn);
        y                = cross(z, x);
    }
    Vec3 apply(Vec3 d) const { return unit(x * d.x + y * d.y + z * d.z); }
};

struct Moment {
    double weight{}, first{}, second{};
    void add(float cosine, double d) {
        // A narrower kernel keeps nearby blockers directional.
        const double w = sq(sq(sq(sq(sq(cosine)))));
        weight += w;
        first += w * d;
        second += w * d * d;
    }
};
struct Color {
    double r{}, g{}, b{};
    void add(Vec3 c, float w) {
        r += double(c.x) * w;
        g += double(c.y) * w;
        b += double(c.z) * w;
    }
    Vec3 mean(double w) const { return {float(r / w), float(g / w), float(b / w)}; }
};
struct Flux {
    Color sky, bounce, emitters;
    double weight{};
};

uint32_t rayKey(uint32_t key, uint32_t pass, uint32_t lane) {
    return scramble((key ^ 0xcafef00du) + (pass * rays + lane) * 0x9e3779b9u);
}

// Both the offline path integral and live replay use the same octahedral texels.
// Accumulate in double precision to check the GPU's parallel float implementation.
struct Accumulator {
    std::array<Flux, Probe::light_side * Probe::light_side> flux{};
    std::array<Moment, Probe::distance_side * Probe::distance_side> moments{};
    void add(const Directions& directions, Vec3 d, float spacing, const ProbeRadiance& obs,
             const ProbeHit* extra = nullptr) {
        for (size_t k = 0; k < flux.size(); ++k) {
            auto& f = flux[k];
            if (extra) {
                const float connected = dot(extra->localDirection, directions.light[k]);
                if (connected > 0) f.bounce.add(extra->localConnection, connected);
                const float emitter = dot(extra->emitterDirection, directions.light[k]);
                if (emitter > 0) f.emitters.add(extra->emitterConnection, emitter);
            }
            const float w = dot(d, directions.light[k]);
            if (w <= 0) continue;
            f.weight += w;
            if (obs.distance < 0)
                f.sky.add(obs.light, w);
            else {
                f.bounce.add(obs.light, w);
                f.emitters.add(obs.emission, w);
            }
        }
        // Only distance moments are local. Far geometry still contributes light.
        const float distance = obs.distance < 0 ? 2 * spacing : std::min(obs.distance, 2 * spacing);
        for (size_t k = 0; k < moments.size(); ++k) {
            const float c = dot(d, directions.distance[k]);
            if (c > 0) moments[k].add(c, distance);
        }
    }
    bool finish(Probe& probe, const Probe* prior = nullptr) const {
        constexpr float history = ProbeUpdate::history_weight;
        for (size_t k = 0; k < flux.size(); ++k) {
            const auto& f = flux[k];
            if (!(f.weight > 0)) return false;
            auto& l = probe.light[k];
            l       = {f.sky.mean(f.weight), f.bounce.mean(f.weight), f.emitters.mean(f.weight)};
            if (prior) {
                const auto& p = prior->light[k];
                l             = {mix(l.sky, p.sky, history), mix(l.bounce, p.bounce, history),
                                 mix(l.emitters, p.emitters, history)};
            }
        }
        for (size_t k = 0; k < moments.size(); ++k) {
            const auto& m = moments[k];
            if (!(m.weight > 0)) return false;
            auto& d = probe.distance[k];
            d       = {float(m.first / m.weight), float(m.second / m.weight)};
            if (prior) {
                const auto& p = prior->distance[k];
                d = {std::lerp(d.mean, p.mean, history), std::lerp(d.square, p.square, history)};
            }
        }
        return true;
    }
};

Probe gather(const World& world, const Frame& frame, const Directions& directions,
             const ProbeGrid& grid, uint32_t index, const ProbeSettings& settings) {
    const Vec3 center  = grid.center(index);
    const uint32_t key = scramble(index ^ scramble(settings.seed));
    Accumulator accum;
    Counts counters{};
    for (uint32_t pass = 0; pass < settings.passes; ++pass) {
        const Rotation rotation(scramble(key + pass * 0x9e3779b9u));
        for (uint32_t i = 0; i < rays; ++i) {
            const auto d = rotation.apply(directions.sphere[i]);
            Sampler rng{rayKey(key, pass, i)};
            ProbeHit first;
            first.query.key = rng.state;
            const auto path = integrate(world, frame, {center, d}, infinity, rng, counters, &first);
            // Misses reach the sky. At a surface, the tracer returns all
            // reflected transport separately from the first hit's own glow.
            const Vec3 reflected = path.direct + path.environment + path.indirect;
            accum.add(directions, d, grid.spacing,
                      {reflected, path.hit ? first.distance : -1.f, first.emission}, &first);
        }
    }
    Probe probe;
    accum.finish(probe);
    return probe;
}
template <class Work>
void forEachProbe(uint32_t count, unsigned workers, Work visit) {
    std::atomic<uint32_t> next{};
    auto worker = [&] {
        for (;;) {
            const uint32_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) return;
            visit(i);
        }
    };
    {
        std::vector<std::jthread> pool;
        for (unsigned i = 1; i < std::min(workers, count); ++i)
            pool.emplace_back(worker);
        worker();
    }
}
uint32_t validateReplay(const ProbeRaySettings& settings, std::span<const Vec3> replay) {
    const auto count = settings.grid.size();
    require(std::isfinite(settings.max_distance) && settings.max_distance > 0,
            "Invalid probe ray distance");
    if (!replay.empty()) {
        require(replay.size() == size_t(count) * rays, "Incomplete direction capture");
        for (auto d : replay)
            require(std::abs(dot(d, d) - 1.f) < 1.e-5f, "Expected a unit probe direction");
    }
    return count;
}
template <class Work>
void replayRays(const ProbeRaySettings& settings, std::span<const Vec3> replay, uint32_t count,
                unsigned workers, Work visit) {
    forEachProbe(count, workers, [&](uint32_t i) {
        std::array<Vec3, rays> generated;
        if (replay.empty()) generated = probe_directions(settings, i);
        const auto* directions =
            replay.empty() ? generated.data() : replay.data() + size_t(i) * rays;
        visit(i, directions);
    });
}
}  // namespace

std::vector<ProbeRayHit> traceProbes(const World& world, unsigned workers,
                                     const ProbeRaySettings& settings,
                                     std::span<const Vec3> replay) {
    const auto count = validateReplay(settings, replay);
    std::vector<ProbeRayHit> hits(size_t(count) * rays);
    replayRays(settings, replay, count, workers, [&](uint32_t i, const Vec3* directions) {
        const auto origin = settings.grid.center(i);
        const auto key    = scramble(i ^ scramble(settings.seed));
        for (uint32_t lane = 0; lane < rays; ++lane) {
            const auto d = directions[lane];
            const ProbeQuery query{rayKey(key, settings.pass, lane), settings.mask};
            Sampler rng{query.key};
            Hit hit;
            if (!world.intersect({origin, d}, settings.max_distance, rng, hit, Query::closest,
                                 nullptr, &query))
                continue;
            const auto& obj = *hit.object;
            const auto& t   = obj.mesh->triangles[hit.triangle];
            const auto n    = unit(
                cross(affine::vector(obj.world, t.b - t.a), affine::vector(obj.world, t.c - t.a)));
            const bool front              = dot(n, d) <= 0;
            hits[size_t(i) * rays + lane] = {front ? n : -n,  hit.bary.t,
                                             obj.draw_index,  t.first / 3,
                                             obj.object_id,   obj.material.material_id,
                                             hit.bary.u,      hit.bary.v,
                                             uint32_t(front), obj.ray_mask};
        }
    });
    return hits;
}

std::vector<ProbeRadiance> lightProbes(const World& world, unsigned workers,
                                       const ProbeRaySettings& settings, const Lighting& lighting,
                                       std::span<const Vec3> replay, PointLight primary,
                                       const ProbeVolume* previous) {
    require(!previous || previous->grid() == settings.grid, "Mismatched probe feedback grid");
    const auto count = validateReplay(settings, replay);
    auto source      = lighting;
    source.effect    = {};
    std::vector<PointLight> points;
    if (primary.intensity != Vec3{}) {
        if (primary.radius == 0) primary.radius = 1;
        points.push_back(primary);
        points.insert(points.end(), source.points.begin(), source.points.end());
        source.points = points;
    }
    const Frame frame(Camera{}, source, Settings{1, 1, settings.seed, 0});
    std::vector<ProbeRadiance> results(size_t(count) * rays);
    replayRays(settings, replay, count, workers, [&](uint32_t i, const Vec3* directions) {
        const auto origin = settings.grid.center(i);
        const auto key    = scramble(i ^ scramble(settings.seed));
        for (uint32_t lane = 0; lane < rays; ++lane) {
            const ProbeQuery query{rayKey(key, settings.pass, lane), settings.mask};
            results[size_t(i) * rays + lane] = lightProbeHit(
                world, frame, {origin, directions[lane]}, settings.max_distance, query, previous);
        }
    });
    return results;
}

std::shared_ptr<const ProbeVolume> fill(const World& world, unsigned workers, const ProbeGrid& grid,
                                        const Lighting& lighting, const ProbeSettings& settings) {
    const uint32_t count = grid.size();
    require(settings.passes && settings.passes <= UINT32_MAX / rays, "Invalid probe pass count");
    auto source   = lighting;
    source.effect = {};  // A probe sees scene radiance independently of the camera style.
    const Frame frame(Camera{}, source, Settings{1, 1, settings.seed, settings.bounces});
    const Directions directions;
    std::vector<Probe> data(count);
    forEachProbe(count, workers, [&](uint32_t i) {
        data[i] = gather(world, frame, directions, grid, i, settings);
    });
    return std::make_shared<const ProbeVolume>(grid, std::move(data));
}
}  // namespace engine::trace::detail

namespace engine::trace {
std::shared_ptr<const ProbeVolume> blend_probe_rays(const ProbeRaySettings& settings,
                                                    std::span<const ProbeRadiance> observations,
                                                    std::span<const Vec3> replay,
                                                    const ProbeVolume* previous, unsigned workers) {
    using namespace detail;
    const auto count = validateReplay(settings, replay);
    require(!previous || previous->grid() == settings.grid, "Mismatched probe history grid");
    require(observations.size() == size_t(count) * rays, "Incomplete radiance capture");
    for (const auto& obs : observations)
        require(positive(obs.light) && positive(obs.emission) && std::isfinite(obs.distance),
                "Invalid probe observation");
    const Directions directions;
    std::atomic<bool> covered = true;
    std::vector<Probe> data(count);
    replayRays(settings, replay, count, workers, [&](uint32_t i, const Vec3* pattern) {
        Accumulator accum;
        for (uint32_t lane = 0; lane < rays; ++lane)
            accum.add(directions, pattern[lane], settings.grid.spacing,
                      observations[size_t(i) * rays + lane]);
        if (!accum.finish(data[i], previous ? &previous->data()[i] : nullptr)) covered = false;
    });
    require(covered.load(), "Incomplete angular coverage");
    return std::make_shared<const ProbeVolume>(settings.grid, std::move(data));
}

std::array<Vec3, ProbeRaySettings::rays_per_probe> probe_directions(
    const ProbeRaySettings& settings, uint32_t probe) {
    using namespace detail;
    static const Directions directions;
    const uint32_t key = scramble(probe ^ scramble(settings.seed));
    const Rotation rotation(scramble(key + settings.pass * 0x9e3779b9u));
    auto result = directions.sphere;
    for (auto& d : result)
        d = rotation.apply(d);
    return result;
}
}  // namespace engine::trace
