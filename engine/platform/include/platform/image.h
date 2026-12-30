#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace platform {
struct Pixels {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;  // Straight alpha, row zero at the top.
};
bool load_image(const char* path, Pixels& pixels, bool data = false);
bool load_image(std::span<const uint8_t> encoded, Pixels& pixels, bool data = false);
bool save_bgra(const char* path, uint32_t width, uint32_t height, void* pixels);
}  // namespace platform
