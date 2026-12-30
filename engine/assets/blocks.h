#pragma once
#include "assets/texture.h"

namespace assets::blocks {
void encode(Encoding encoding, const Mip& level, std::span<const uint8_t> pixels,
            std::span<uint8_t> output);
void decode(Encoding encoding, const Mip& level, std::span<const uint8_t> blocks,
            std::span<uint8_t> output);
}  // namespace assets::blocks
