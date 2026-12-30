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
}  // namespace assets
