#pragma once
#include <cstdint>
#include <vector>
namespace gpu {
// Lat-long atlas. Six GGX reflection bands followed by cosine-weighted diffuse.
constexpr int skyWidth = 128, skyHeight = 64, skyBands = 7;
std::vector<uint16_t> bake_environment();
}  // namespace gpu
