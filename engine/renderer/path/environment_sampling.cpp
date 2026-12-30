#include "world.h"

namespace engine::trace::detail {
namespace {
const assets::Panorama* checked(const assets::Panorama& p) {
    if (!p.width && !p.height && p.pixels.empty()) return nullptr;
    for (const auto& c : p.pixels)
        require(positive(c), "Panorama radiance must be finite and nonnegative");
    return &p;
}
Vec3 sphere(float phi, float y) {
    const float r = std::sqrt(std::max(0.f, 1 - y * y));
    return {r * std::cos(phi), y, r * std::sin(phi)};
}
}  // namespace

Environment::Environment(const assets::Panorama& p) : sky(checked(p)) {
    const int w = sky.width, h = sky.height;
    for (int i = 0; i <= h; ++i)
        edge.push_back(std::sin((float(i) / h - .5f) * pi));
    for (int y = 0; y < h; ++y) {
        // The solid angle of a lat-long cell is proportional to its height
        // in sin(latitude). Draw uniformly within that spherical segment.
        const float omega = (edge[y + 1] - edge[y]) * (2 * pi / w);
        solid.push_back(omega);
        for (int x = 0; x < w; ++x) {
            const auto c = sky.colors.empty() ? sky.sample(sphere(((x + .5f) / w - .5f) * 2 * pi,
                                                                  (edge[y + 1] + edge[y]) * .5f))
                                              : sky.colors[size_t(y) * w + x];
            // Keep support for illumination between black texel centers.
            cells.add(double(omega) * (luminance(c) + 1.e-7));
        }
    }
}
Vec3 Environment::choose(Sampler& rng, float& density) const {
    const unsigned i = cells.choose(rng.next()), x = i % sky.width, y = i / sky.width;
    const float phi      = ((x + rng.next()) / sky.width - .5f) * 2 * pi;
    const float altitude = edge[y] + (edge[y + 1] - edge[y]) * rng.next();
    density              = cells.probability(i) / solid[y];
    return sphere(phi, altitude);
}
float Environment::pdf(Vec3 d) const {
    const float u = .5f + std::atan2(d.z, d.x) / (2 * pi);
    const float v = .5f + std::asin(std::clamp(d.y, -1.f, 1.f)) / pi;
    const int x   = std::clamp(int(u * sky.width), 0, sky.width - 1);
    const int y   = std::clamp(int(v * sky.height), 0, sky.height - 1);
    return cells.probability(y * sky.width + x) / solid[y];
}
}  // namespace engine::trace::detail
