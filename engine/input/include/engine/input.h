#pragma once

namespace engine {
struct Input {
    float forward = 0, right = 0, up = 0;
    float lookX = 0, lookY = 0;
    bool fast = false;
};
}  // namespace engine
