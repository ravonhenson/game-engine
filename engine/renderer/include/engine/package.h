#pragma once
#include <filesystem>

namespace engine {
// A manifest next to the player identifies a package. Resolve once so a
// missing resource or a change of working directory cannot switch modes.
const std::filesystem::path& package_root();
}  // namespace engine
