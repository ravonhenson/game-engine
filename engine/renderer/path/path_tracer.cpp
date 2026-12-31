#include <atomic>
#include <optional>
#include <thread>

#include "integrator.h"

namespace engine::trace {
using namespace detail;
namespace {
// Randomly shifted Halton points for the first light and scattering decisions.
// Base 2 is already used by the camera. Refresh the shift every block to
// keep long sequences progressive without an unbounded sample table.
constexpr uint32_t sequenceLength = 4096, dimensions = Sampler::dimensions;
using Point = std::array<uint32_t, dimensions>;
const auto& sequence() {
    static const auto points = []() {
        constexpr std::array<uint32_t, dimensions> primes{3,  5,  7,  11, 13, 17, 19, 23,
                                                          29, 31, 37, 41, 43, 47, 53, 59};
        std::vector<Point> table(sequenceLength);
        for (uint32_t n = 0; n < table.size(); ++n)
            for (unsigned d = 0; d < dimensions; ++d) {
                const auto base = primes[d];
                double x = 0, place = 1. / base;
                for (uint32_t k = n; k; k /= base, place /= base)
                    x += (k % base) * place;
                table[n][d] = uint32_t(x * 4294967296.);
            }
        return table;
    }();
    return points;
}

struct Sum {
    double r{}, g{}, b{};
    void add(Vec3 v) {
        r += v.x;
        g += v.y;
        b += v.z;
    }
    Vec3 mean(uint32_t n) const { return {float(r / n), float(g / n), float(b / n)}; }
};
struct Pixel {
    Sum direct, environment, indirect, blockedSky;
    Sum primary, diffuseSky, diffuseBounce, diffuseEmitters, reflectedSpecular;
    uint32_t covered{};
    void add(const Sample& s) {
        direct.add(s.direct);
        environment.add(s.environment);
        indirect.add(s.indirect);
        blockedSky.add(s.blockedSky);
        if (s.hit) {
            primary.add(s.primary);
            diffuseSky.add(s.diffuseSky);
            diffuseBounce.add(s.diffuseBounce);
            diffuseEmitters.add(s.diffuseEmitters);
            reflectedSpecular.add(high((s.direct - s.primary - s.diffuseEmitters) +
                                           (s.environment - s.diffuseSky) +
                                           (s.indirect - s.diffuseBounce),
                                       {}));
        }
        covered += s.hit;
    }
};
struct Lens {
    Basis basis;
    float width, height, inv;
    Lens(const Camera& c, uint32_t w, uint32_t h)
        : basis(camera_basis(c.yaw, c.pitch)),
          width(float(w)),
          height(float(h)),
          inv(1 / (height * c.focal_length)) {}
    Vec3 direction(float x, float y) const {
        return unit(basis.forward + basis.right * ((2 * x - width) * inv) +
                    basis.up * ((height - 2 * y) * inv));
    }
};
// Digitally shifted Sobol points. Sample indices always start at the number
// of completed samples, so a progressive render never repeats a stratum.
std::array<uint32_t, 2> sobol(uint32_t n) {
    uint32_t x = 0, y = 0, a = 0x80000000u, b = a;
    for (; n; n >>= 1, a >>= 1, b ^= b >> 1)
        if (n & 1u) {
            x ^= a;
            y ^= b;
        }
    return {x, y};
}
}  // namespace

Vec3 camera_direction(const Camera& c, uint32_t w, uint32_t h, float x, float y) {
    require(w && h && c.focal_length > 0, "Invalid camera resolution or focal length");
    return Lens(c, w, h).direction(x, y);
}

struct PathTracer::Impl {
    Stats stats;
    World world;
    unsigned workers;
    std::optional<Frame> current;
    std::vector<Pixel> film;
    std::vector<Sum> distantSky;
    Impl(Scene&& scene, unsigned count)
        : world(std::move(scene), stats),
          workers(count ? count : std::max(1u, std::thread::hardware_concurrency())) {}

    void clear() {
        current.reset();
        film.clear();
        distantSky.clear();
        stats.samples = 0;
        stats.rays = stats.shadow_rays = 0;
    }
    void render(const Camera& camera, const Lighting& lighting, const Settings& s, uint32_t count) {
        require(count > 0, "Expected a positive sample count");
        Frame frame(camera, lighting, s);
        if (!current || frame != *current) {
            clear();
            film.resize(size_t(s.width) * s.height);
            if (s.sky_visibility_start > 0) distantSky.resize(film.size());
            current = std::move(frame);
        }
        require(count <= UINT32_MAX - stats.samples, "Reference sample count overflow");
        const auto first = stats.samples, end = first + count;
        const Lens lens(camera, s.width, s.height);
        constexpr uint32_t tile = 8;
        const auto columns      = (s.width + tile - 1) / tile,
                   total        = columns * ((s.height + tile - 1) / tile);
        const auto active       = std::min(total, workers);
        const auto& points      = sequence();
        std::atomic<uint32_t> next{};
        std::atomic<bool> invalid{};
        std::vector<Counts> work(active);
        auto worker = [&](unsigned id) {
            Counts counters;
            for (;;) {
                const auto index = next.fetch_add(1, std::memory_order_relaxed);
                if (index >= total || invalid.load(std::memory_order_relaxed)) {
                    work[id] = counters;
                    return;
                }
                const auto x0 = (index % columns) * tile, y0 = (index / columns) * tile;
                for (auto y = y0; y < std::min(y0 + tile, s.height); ++y)
                    for (auto x = x0; x < std::min(x0 + tile, s.width); ++x) {
                        const auto pixel = y * s.width + x;
                        auto& value      = film[pixel];
                        const auto key   = scramble(pixel ^ scramble(s.seed)),
                                   sy    = scramble(key + 0x6a09e667u);
                        for (uint32_t i = first; i < end; ++i) {
                            Sampler rng{scramble(key + i * 0x9e3779b9u),
                                        points[i % sequenceLength].data(),
                                        key + 0x582347abu + (i / sequenceLength) * 0x68e31da4u};
                            float dx = .5f, dy = .5f;
                            if (s.pixel_grid != 1) {
                                const auto uv = sobol(i);
                                dx            = uniform(key ^ uv[0]);
                                dy            = uniform(sy ^ uv[1]);
                                // A complete power-of-four Sobol prefix visits
                                // every subpixel exactly once before repeating.
                                if (s.pixel_grid) {
                                    dx = (std::floor(dx * s.pixel_grid) + .5f) / s.pixel_grid;
                                    dy = (std::floor(dy * s.pixel_grid) + .5f) / s.pixel_grid;
                                }
                            }
                            const auto d  = lens.direction(x + dx, y + dy);
                            const float z = dot(lens.basis.forward, d);
                            auto result =
                                integrate(world, *current, {camera.position, d, camera.nearest / z},
                                          camera.farthest / z, rng, counters);
                            if (!positive(result.direct) || !positive(result.indirect) ||
                                !positive(result.environment) || !positive(result.blockedSky) ||
                                !positive(result.distantSky) ||
                                !finite(result.direct + result.indirect + result.environment)) {
                                invalid.store(true);
                                return;
                            }
                            value.add(result);
                            if (!distantSky.empty()) distantSky[pixel].add(result.distantSky);
                        }
                    }
            }
        };
        try {
            std::vector<std::jthread> pool;
            for (unsigned i = 1; i < active; ++i)
                pool.emplace_back(worker, i);
            worker(0);
        } catch (...) {
            clear();
            throw;
        }
        if (invalid) {
            clear();
            throw std::runtime_error("Invalid path radiance. Reference accumulation discarded.");
        }
        for (const auto& item : work) {
            stats.rays += item.rays;
            stats.shadow_rays += item.shadows;
        }
        stats.samples = end;
    }
};

PathTracer::PathTracer(Scene scene, unsigned workers) {
    require(workers <= 256, "Too many reference workers");
    impl_ = std::make_unique<Impl>(std::move(scene), workers);
}
PathTracer::~PathTracer()                                = default;
PathTracer::PathTracer(PathTracer&&) noexcept            = default;
PathTracer& PathTracer::operator=(PathTracer&&) noexcept = default;

void PathTracer::set_scene(Scene scene) {
    impl_ = std::make_unique<Impl>(std::move(scene), impl_->workers);
}
void PathTracer::reset() {
    impl_->clear();
}
const Stats& PathTracer::stats() const {
    return impl_->stats;
}
void PathTracer::render(const Camera& c, const Lighting& l, const Settings& s, uint32_t samples) {
    impl_->render(c, l, s, samples);
}
std::shared_ptr<const ProbeVolume> PathTracer::fill_probes(const ProbeGrid& grid,
                                                           const Lighting& lighting,
                                                           const ProbeSettings& settings) const {
    return detail::fill(impl_->world, impl_->workers, grid, lighting, settings);
}
std::optional<float> PathTracer::focus_distance(const Camera& camera) const {
    const Frame frame(camera, {}, {});
    const auto forward = camera_basis(frame.yaw, frame.pitch).forward;
    Sampler rng{1};
    Hit hit;
    if (!impl_->world.intersect({frame.eye, forward, frame.nearPlane}, frame.farPlane, rng, hit))
        return std::nullopt;
    return hit.bary.t;
}
std::vector<ProbePlacement> PathTracer::place_probes(const ProbeRaySettings& settings) const {
    return detail::placeProbes(impl_->world, impl_->workers, settings);
}
std::vector<ProbeRayHit> PathTracer::trace_probe_rays(
    const ProbeRaySettings& settings, std::span<const Vec3> directions,
    std::span<const ProbePlacement> placements) const {
    return detail::traceProbes(impl_->world, impl_->workers, settings, directions, placements);
}
std::vector<ProbeRadiance> PathTracer::light_probe_rays(
    const ProbeRaySettings& settings, const Lighting& lighting, std::span<const Vec3> directions,
    PointLight primary, const ProbeVolume* previous, std::span<const ProbePlacement> placements,
    const ProbeChanges& changes) const {
    return detail::lightProbes(impl_->world, impl_->workers, settings, lighting, directions,
                               primary, previous, placements, changes);
}
Image PathTracer::image(Layer layer) const {
    const uint32_t n = stats().samples;
    if (!n) return {};
    const auto& s = impl_->current->settings;
    Image result{s.width, s.height, {}};
    result.pixels.reserve(impl_->film.size());
    for (const auto& p : impl_->film) {
        switch (layer) {
            case Layer::direct: result.pixels.push_back(p.direct.mean(n)); break;
            case Layer::indirect: result.pixels.push_back(p.indirect.mean(n)); break;
            case Layer::environment: result.pixels.push_back(p.environment.mean(n)); break;
            case Layer::primary: result.pixels.push_back(p.primary.mean(n)); break;
            case Layer::diffuse_sky: result.pixels.push_back(p.diffuseSky.mean(n)); break;
            case Layer::distant_diffuse_sky:
                result.pixels.push_back(impl_->distantSky.empty()
                                            ? p.diffuseSky.mean(n)
                                            : impl_->distantSky[result.pixels.size()].mean(n));
                break;
            case Layer::diffuse_bounce: result.pixels.push_back(p.diffuseBounce.mean(n)); break;
            case Layer::diffuse_emitters: result.pixels.push_back(p.diffuseEmitters.mean(n)); break;
            case Layer::reflected_specular:
                result.pixels.push_back(p.reflectedSpecular.mean(n));
                break;
            case Layer::unoccluded_sky:
                result.pixels.push_back(p.environment.mean(n) + p.blockedSky.mean(n));
                break;
            case Layer::beauty:
                result.pixels.push_back(p.direct.mean(n) + p.environment.mean(n) +
                                        p.indirect.mean(n));
                break;
        }
    }
    return result;
}
std::vector<float> PathTracer::coverage() const {
    std::vector<float> hits;
    hits.reserve(impl_->film.size());
    for (const auto& p : impl_->film)
        hits.push_back(float(p.covered) / stats().samples);
    return hits;
}
Vec3 PathTracer::sky(Vec3 direction) const {
    return impl_->world.environment.sky.sample(direction);
}
}  // namespace engine::trace
