#pragma once
#include "engine/planet_math.h"

namespace engine::planet {
// Corners of the 20 counterclockwise faces that every grid and tile subdivides.
const std::vector<std::array<Direction, 3>>& base_faces();
}  // namespace engine::planet
