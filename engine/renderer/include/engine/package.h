#pragma once
#include <mach-o/dyld.h>

#include <filesystem>
#include <stdexcept>
#include <string>

namespace engine {
// A manifest next to the player identifies a package. Resolve once so a
// missing resource or a change of working directory cannot switch modes.
inline const std::filesystem::path& package_root() {
    static const auto root = [] {
        namespace fs  = std::filesystem;
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size))
            throw std::runtime_error("Cannot locate executable");
        const auto exe = fs::canonical(path.c_str());
        const auto dir = exe.parent_path();
        if (exe.filename() == "player" && fs::is_regular_file(dir / "project.toml")) return dir;
        return fs::path{};
    }();
    return root;
}
}  // namespace engine
