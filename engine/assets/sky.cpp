#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "assets/panorama.h"
namespace assets {
using engine::Vec3;
namespace {
constexpr float pi = std::numbers::pi_v<float>;
Vec3 normalize(Vec3 v) {
    return v * (1 / std::sqrt(dot(v, v)));
}
// Analytic HDR panorama, in linear radiance. The direct sun is evaluated separately.
Vec3 analytic_sky(Vec3 d) {
    if (d.y < 0) return Vec3{.16f, .115f, .085f} * (1 + .45f * d.y);
    const float haze = std::pow(1 - d.y, 4.f);
    Vec3 sky         = Vec3{.16f, .34f, .65f} * (1 - haze) + Vec3{1.1f, .85f, .59f} * haze;
    const float glow = std::max(0.f, dot(d, normalize({-.75f, .35f, -.5f})));
    return sky + Vec3{4.8f, 3.f, 1.4f} * std::pow(glow, 32.f);
}

}  // namespace

// Build a smaller linear lat-long image before convolution so the filter
// samples an area instead of hitting or missing isolated 4K texels.
SkyMap::SkyMap(const Panorama* image) : width(resolution(image)), height(width / 2) {
    const int w = width, h = height;
    if (!image) return;
    if (!image->width || !image->height || image->width > 65536 || image->height > 65536 ||
        image->pixels.size() != size_t(image->width) * image->height)
        throw std::invalid_argument("Invalid panorama size");
    colors.resize(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const auto top    = (h - 1 - y) * image->height / h;
        const auto bottom = std::max(top + 1, (h - y) * image->height / h);
        for (int x = 0; x < w; ++x) {
            const auto left  = x * image->width / w;
            const auto right = std::max(left + 1, (x + 1) * image->width / w);
            Vec3 sum{};
            for (auto v = top; v < bottom; ++v)
                for (auto u = left; u < right; ++u) {
                    auto c = image->pixels[v * image->width + u];
                    // The direct solar disc is lit and shadowed separately.
                    // Bound very bright samples without changing chromaticity.
                    const float peak = std::max({c.x, c.y, c.z});
                    sum              = sum + (peak > 16.f ? c * (16.f / peak) : c);
                }
            colors[y * w + x] = sum * (1.f / ((bottom - top) * (right - left)));
        }
    }
}

Vec3 SkyMap::sample(Vec3 dir) const {
    if (colors.empty()) return analytic_sky(dir);
    const float u = (std::atan2(dir.z, dir.x) / (2 * pi) + .5f) * width - .5f;
    const float v = std::clamp((std::asin(std::clamp(dir.y, -1.f, 1.f)) / pi + .5f) * height - .5f,
                               0.f, float(height - 1));
    const int x = int(std::floor(u)), y = int(v);
    auto row = [&](int i) {
        const auto* s = colors.data() + i * width;
        const float t = u - x;
        return s[(x + width) % width] * (1 - t) + s[(x + 1) % width] * t;
    };
    return row(y) * (1 - (v - y)) + row(std::min(y + 1, height - 1)) * (v - y);
}
}  // namespace assets
