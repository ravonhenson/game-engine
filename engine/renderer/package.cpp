#include "engine/package.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <mach-o/dyld.h>
#endif

#include <stdexcept>
#include <string>

namespace engine {
namespace {
namespace fs = std::filesystem;

fs::path executable() {
#ifdef _WIN32
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const auto size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (!size) throw std::runtime_error("Cannot locate executable");
        if (size < path.size()) {
            path.resize(size);
            return fs::canonical(path);
        }
        path.resize(path.size() * 2);  // Truncated
    }
#else
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size))
        throw std::runtime_error("Cannot locate executable");
    return fs::canonical(path.c_str());
#endif
}

bool is_player(const fs::path& exe) {
#ifdef _WIN32
    return _wcsicmp(exe.filename().c_str(), L"player.exe") == 0;
#else
    return exe.filename() == "player";
#endif
}
}  // namespace

const fs::path& package_root() {
    static const auto root = [] {
        const auto exe = executable();
        const auto dir = exe.parent_path();
        if (is_player(exe) && fs::is_regular_file(dir / "project.toml")) return dir;
        return fs::path{};
    }();
    return root;
}
}  // namespace engine
