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
}  // namespace

std::vector<uint16_t> bake_environment() {
    std::vector<uint16_t> pixels;
    pixels.reserve(skyWidth * skyHeight * skyBands * 4);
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
        for (int y = 0; y < skyHeight; ++y)
            for (int x = 0; x < skyWidth; ++x) {
                float a = ((x + .5f) / skyWidth - .5f) * 2 * pi,
                      b = ((y + .5f) / skyHeight - .5f) * pi;
                Vec3 n{std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b)};
                Vec3 t{-std::sin(a), 0, std::cos(a)}, v = cross(n, t), sum{};
                float weight = 0;
                for (auto h : local) {
                    Vec3 dir = t * h.x + v * h.y + n * h.z;
                    if (!diffuse) dir = dir * (2 * h.z) + n * (-1);
                    float w = diffuse ? 1 : std::max(0.f, dot(n, dir));
                    if (w > 0) {
                        sum = sum + radiance(dir) * w;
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
