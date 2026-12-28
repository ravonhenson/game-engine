#pragma once

#include <filesystem>

namespace project_shader {
const std::filesystem::path& include_directory();

// The editor captures diagnostics in its private scratch directory. The CLI uses stderr.
void compile(const std::filesystem::path& source, const std::filesystem::path& output,
             const std::filesystem::path& diagnostics = {});
}  // namespace project_shader
