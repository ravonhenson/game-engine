#pragma once
#include <cstdint>
#include <vector>

#include "assets/panorama.h"
namespace gpu {
// Lat-long atlas. Six GGX reflection bands followed by cosine-weighted diffuse.
constexpr unsigned skyBands = 7;
constexpr unsigned skyWidth(const assets::Panorama* image) {
    return assets::SkyMap::resolution(image);
}
std::vector<uint16_t> bake_environment(const assets::Panorama* image = nullptr);
}  // namespace gpu
