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
    std::array<Vec3, rays> sphere{};
    const std::array<Vec3, Probe::light_side * Probe::light_side> light =
        directions<Probe::light_side>();
    const std::array<Vec3, Probe::distance_side * Probe::distance_side> distance =
        directions<Probe::distance_side>();
    Directions() {
        // Fibonacci sphere, rotated independently for each probe and pass.
        for (uint32_t i = 0; i < rays; ++i) {
            const float z = 1 - 2 * (i + .5f) / rays, r = std::sqrt(1 - z * z), a = 2.39996323f * i;
            sphere[i] = {r * std::cos(a), r * std::sin(a), z};
        }
    }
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

Probe gather(const World& world, const Frame& frame, const Directions& directions,
             const ProbeGrid& grid, uint32_t index, const ProbeSettings& settings) {
    const Vec3 center  = grid.center(index);
    const uint32_t key = scramble(index ^ scramble(settings.seed));
    std::array<Flux, Probe::light_side * Probe::light_side> flux{};
    std::array<Moment, Probe::distance_side * Probe::distance_side> moments{};
    Counts counters{};
    for (uint32_t pass = 0; pass < settings.passes; ++pass) {
        const Rotation rotation(scramble(key + pass * 0x9e3779b9u));
        for (uint32_t i = 0; i < rays; ++i) {
            const auto d = rotation.apply(directions.sphere[i]);
            Sampler rng{scramble((key ^ 0xcafef00du) + (pass * rays + i) * 0x9e3779b9u)};
            ProbeHit first;
            const auto path = integrate(world, frame, {center, d}, infinity, rng, counters, &first);
            // Misses reach the sky. At a surface, the tracer returns all
            // reflected transport separately from the first hit's own glow.
            const Vec3 reflected = path.direct + path.environment + path.indirect;
            for (size_t k = 0; k < flux.size(); ++k) {
                auto& f               = flux[k];
                const float connected = dot(first.localDirection, directions.light[k]);
                if (connected > 0) f.bounce.add(first.localConnection, connected);
                const float emitter = dot(first.emitterDirection, directions.light[k]);
                if (emitter > 0) f.emitters.add(first.emitterConnection, emitter);
                const float w = dot(d, directions.light[k]);
                if (w <= 0) continue;
                f.weight += w;
                if (path.hit) {
                    f.bounce.add(reflected, w);
                    f.emitters.add(first.emission, w);
                } else
                    f.sky.add(reflected, w);
            }
            // Only distance moments are local. Far geometry still contributes light.
            const float distance = std::min(first.distance, 2 * grid.spacing);
            for (size_t k = 0; k < moments.size(); ++k) {
                const float c = dot(d, directions.distance[k]);
                if (c > 0) moments[k].add(c, distance);
            }
        }
    }
    Probe probe;
    for (size_t k = 0; k < flux.size(); ++k) {
        const auto& f  = flux[k];
        probe.light[k] = {f.sky.mean(f.weight), f.bounce.mean(f.weight), f.emitters.mean(f.weight)};
    }
    for (size_t k = 0; k < moments.size(); ++k) {
        const auto& m     = moments[k];
        probe.distance[k] = {float(m.first / m.weight), float(m.second / m.weight)};
    }
    return probe;
}
}  // namespace

std::shared_ptr<const ProbeVolume> fill(const World& world, unsigned workers, const ProbeGrid& grid,
                                        const Lighting& lighting, const ProbeSettings& settings) {
    const uint32_t count = grid.size();
    require(settings.passes && settings.passes <= UINT32_MAX / rays, "Invalid probe pass count");
    auto source   = lighting;
    source.effect = {};  // A probe sees scene radiance independently of the camera style.
    const Frame frame(Camera{}, source, Settings{1, 1, settings.seed, settings.bounces});
    const Directions directions;
    std::vector<Probe> data(count);
    std::atomic<uint32_t> next{};
    auto worker = [&] {
        for (;;) {
            const uint32_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) return;
            data[i] = gather(world, frame, directions, grid, i, settings);
        }
    };
    {
        std::vector<std::jthread> pool;
        for (unsigned i = 1; i < std::min(workers, count); ++i)
            pool.emplace_back(worker);
        worker();
    }
    return std::make_shared<const ProbeVolume>(grid, std::move(data));
}
}  // namespace engine::trace::detail
