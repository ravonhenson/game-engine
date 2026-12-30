#pragma once

#include <cmath>
#include <cstdint>

namespace engine {
enum class AlphaMode : uint32_t { opaque, mask, blend };

struct Alpha {
    AlphaMode mode{};
    float factor = 1, cutoff = .5f;

    // A glTF cutoff above 1 intentionally discards the entire surface.
    bool valid() const {
        return mode <= AlphaMode::blend && factor >= 0 && factor <= 1 && std::isfinite(cutoff) &&
               cutoff >= 0;
    }
};
}  // namespace engine
