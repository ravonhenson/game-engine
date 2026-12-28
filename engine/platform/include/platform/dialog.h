#pragma once
#include <optional>
#include <string>

namespace platform {
// Choose an existing project directory or create an empty folder to initialize.
std::optional<std::string> project_directory();
void project_error(const char* error);
}  // namespace platform
