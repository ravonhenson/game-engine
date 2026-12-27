#pragma once
#include <filesystem>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace experiment {
// Validate all CLI paths together before opening a socket, a window or an output.
inline void check_trace_paths(std::initializer_list<std::string_view> paths) {
    namespace fs = std::filesystem;
    std::vector<fs::path> seen;
    for (auto name : paths) {
        if (name.empty()) continue;
        const auto path   = fs::absolute(name);
        const bool exists = fs::exists(path);
        if (!exists && fs::is_symlink(path)) throw std::invalid_argument("dangling output symlink");
        const auto resolved = fs::weakly_canonical(path);
        for (const auto& other : seen)
            if (resolved == other || (exists && fs::exists(other) && fs::equivalent(path, other)))
                throw std::invalid_argument("replay and output paths must be distinct");
        seen.push_back(resolved);
    }
}
}  // namespace experiment
