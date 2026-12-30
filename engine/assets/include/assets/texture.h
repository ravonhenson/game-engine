#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace assets {
// Color is sRGB. Other maps are linear. Normals require vector filtering.
enum class TextureUse : uint32_t { color, normal, data };
enum class Encoding : uint32_t { rgba8, bc1, bc3, bc5 };
struct Mip {
    uint32_t width, height;
    std::size_t offset, bytes;
};
struct TextureData {
    uint32_t width{}, height{};
    TextureUse use{};
    Encoding encoding{};
    std::vector<uint8_t> bytes;  // all levels, largest first, tightly packed

    // Layout is derived, never trusted from a file. Empty for invalid input.
    std::vector<Mip> layout() const;
    bool valid() const;
};

// Takes RGBA8 pixels, top row first. Compression is intended for offline cooking.
TextureData prepare_texture(uint32_t width, uint32_t height, TextureUse use,
                            std::span<const uint8_t> rgba, bool compress = false);
// Portable fallback for GPUs without BC texture formats.
TextureData decompress(const TextureData& source);
// Decode just the original level for offline CPU sampling.
std::vector<uint8_t> base_pixels(const TextureData& source);
}  // namespace assets
