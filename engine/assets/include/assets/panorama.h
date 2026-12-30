#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "engine/math.h"

namespace assets {
// Linear, north at row zero. Keep HDR radiance separate from 8-bit PBR maps.
struct Panorama {
    unsigned width{}, height{};
    std::vector<engine::Vec3> pixels;
};
bool load_panorama(const std::filesystem::path& path, Panorama& out, std::string& error);

// Unconvolved incident radiance shared by the reference tracer and the Vulkan
// environment baker. South at row zero, periodic in longitude.
struct SkyMap {
    static constexpr unsigned resolution(const Panorama* image) { return image ? 256 : 128; }
    explicit SkyMap(const Panorama* image = nullptr);
    engine::Vec3 sample(engine::Vec3 direction) const;
    int width, height;
    std::vector<engine::Vec3> colors;
};
}  // namespace assets
