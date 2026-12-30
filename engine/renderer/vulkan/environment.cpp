#include "vulkan/environment.h"

#include <algorithm>
#include <bit>
#include <numbers>
#ifdef _MSC_VER
#include <DirectXPackedVector.h>
#endif

#include "engine/math.h"

namespace gpu {
namespace {
using engine::dot;
using engine::Vec3;
constexpr float pi = std::numbers::pi_v<float>;
Vec3 normalize(Vec3 v) {
    return v * (1 / std::sqrt(dot(v, v)));
}
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Analytic HDR panorama, in linear radiance. The direct sun is evaluated separately.
Vec3 radiance(Vec3 d) {
    if (d.y < 0) return Vec3{.16f, .115f, .085f} * (1 + .45f * d.y);
    const float haze = std::pow(1 - d.y, 4.f);
    Vec3 sky         = Vec3{.16f, .34f, .65f} * (1 - haze) + Vec3{1.1f, .85f, .59f} * haze;
    const float glow = std::max(0.f, dot(d, normalize({-.75f, .35f, -.5f})));
    return sky + Vec3{4.8f, 3.f, 1.4f} * std::pow(glow, 32.f);
}
// Build a smaller linear lat-long image before convolution so the filter
// samples an area instead of hitting or missing isolated 4K texels.
struct SkyMap {
    int width, height;
    std::vector<Vec3> colors;
    SkyMap(const assets::Panorama* image, int w, int h) : width(w), height(h) {
        if (!image) return;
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

    Vec3 sample(Vec3 dir) const {
        const float u = (std::atan2(dir.z, dir.x) / (2 * pi) + .5f) * width - .5f;
        const float v =
            std::clamp((std::asin(std::clamp(dir.y, -1.f, 1.f)) / pi + .5f) * height - .5f, 0.f,
                       float(height - 1));
        const int x = int(std::floor(u)), y = int(v);
        auto row = [&](int i) {
            const auto* s = colors.data() + i * width;
            const float t = u - x;
            return s[(x + width) % width] * (1 - t) + s[(x + 1) % width] * t;
        };
        return row(y) * (1 - (v - y)) + row(std::min(y + 1, height - 1)) * (v - y);
    }
};
}  // namespace

std::vector<uint16_t> bake_environment(const assets::Panorama* image) {
    const int width = skyWidth(image), height = width / 2;
    const SkyMap sky(image, width, height);
    std::vector<uint16_t> pixels;
    pixels.reserve(width * height * skyBands * 4);
    for (int band = 0; band < skyBands; ++band) {
        bool diffuse    = band == skyBands - 1;
        float roughness = float(band) / (skyBands - 2);
        float alpha     = roughness * roughness;
        // Stratify the azimuth and elevation of the integration samples.
        constexpr int count = 96;
        Vec3 local[count];
        for (int i = 0; i < count; ++i) {
            float u = (i + .5f) / count, phi = i * 2.39996323f;
            float z =
                diffuse ? std::sqrt(1 - u) : std::sqrt((1 - u) / (1 + (alpha * alpha - 1) * u));
            float r  = std::sqrt(std::max(0.f, 1 - z * z));
            local[i] = {r * std::cos(phi), r * std::sin(phi), z};
        }
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                float a = ((x + .5f) / width - .5f) * 2 * pi, b = ((y + .5f) / height - .5f) * pi;
                Vec3 n{std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b)};
                Vec3 t{-std::sin(a), 0, std::cos(a)}, v = cross(n, t), sum{};
                float weight = 0;
                if (image && !band) {
                    sum    = sky.colors[y * width + x];
                    weight = 1;
                } else
                    for (auto h : local) {
                        Vec3 dir = t * h.x + v * h.y + n * h.z;
                        if (!diffuse) dir = dir * (2 * h.z) + n * (-1);
                        float w = diffuse ? 1 : std::max(0.f, dot(n, dir));
                        if (w > 0) {
                            sum = sum + (image ? sky.sample(dir) : radiance(dir)) * w;
                            weight += w;
                        }
                    }
                for (float channel : {sum.x / weight, sum.y / weight, sum.z / weight, 1.f})
#ifdef _MSC_VER
                    pixels.push_back(DirectX::PackedVector::XMConvertFloatToHalf(channel));
#else
                    pixels.push_back(std::bit_cast<uint16_t>(static_cast<_Float16>(channel)));
#endif
            }
    }
    return pixels;
}
}  // namespace gpu
