#pragma once
#include <filesystem>

#include "island/world.h"

namespace island {
// Version 1 stores authored state only. Failed loads and saves leave the previous state intact.
[[nodiscard]] bool load(World& world, const std::filesystem::path& file);
[[nodiscard]] bool save(const World& world, const std::filesystem::path& file);
}  // namespace island
