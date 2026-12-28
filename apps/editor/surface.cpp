#include "surface.h"

#ifndef _WIN32
#include <unistd.h>
#endif

#include <cerrno>
#include <iostream>
#include <random>
#include <sstream>
#include <system_error>
#include <utility>

#include "engine/project.h"
#include "surface_compiler.h"

namespace editor {
namespace fs = std::filesystem;
namespace {
using engine::project::read_file;

// glslc depfiles don't escape spaces, and an absent include may not
// appear in a depfile at all. Resolve literal includes again on each poll,
// including local files that can appear and shadow the engine fallback.
void collect(const fs::path& path, std::map<fs::path, std::string>& files) {
    if (!fs::exists(path)) return;
    if (!fs::is_regular_file(path)) throw std::runtime_error("Expected a file at " + path.string());
    auto [it, fresh] = files.try_emplace(fs::canonical(path));
    if (!fresh) return;
    it->second = read_file(path);
    std::istringstream source(it->second);
    for (std::string line; std::getline(source, line);) {
        auto start = line.find_first_not_of(" \t");
        if (start == line.npos || line[start] != '#') continue;
        start = line.find_first_not_of(" \t", start + 1);
        if (start == line.npos || line.compare(start, 7, "include") != 0) continue;
        start = line.find_first_not_of(" \t", start + 7);
        if (start == line.npos || (line[start] != '"' && line[start] != '<')) continue;
        const auto end = line.find(line[start] == '"' ? '"' : '>', start + 1);
        if (end == line.npos || end == start + 1) continue;
        const auto name  = line.substr(start + 1, end - start - 1);
        const auto local = path.parent_path() / name;
        collect(line[start] == '"' && fs::exists(local)
                    ? local
                    : project_shader::include_directory() / name,
                files);
    }
}

}  // namespace

struct Surface::Output {
    fs::path dir;
    Output() {
#ifdef _WIN32
        std::random_device random;
        do {
            dir = fs::temp_directory_path() / ("editor-shader-" + std::to_string(random()) + "-" +
                                               std::to_string(random()));
        } while (!fs::create_directory(dir));
#else
        auto pattern = (fs::temp_directory_path() / "editor-shader-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            throw std::system_error(errno, std::generic_category(), "Creating shader directory");
        dir = pattern;
#endif
    }
    ~Output() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

Surface::Surface(engine::Engine& app, const fs::path& project)
    : app_(app), source_(project / "shaders/scene.frag") {}
Surface::~Surface() = default;

bool Surface::poll() {
    try {
        // A partial read must invalidate the snapshot, even if the author
        // subsequently restores exactly the contents we last compiled.
        const auto previous = std::exchange(files_, {});
        decltype(files_) files;
        collect(source_, files);
        files_ = std::move(files);
        if (files_.empty()) {
            if (!active_) {
                error_.clear();
                return false;
            }
            if (!app_.reload_surface({}))
                throw std::runtime_error("Cannot restore the built-in surface");
            active_.reset();
        } else {
            if (files_ == previous) return false;
            auto candidate    = std::make_unique<Output>();
            const auto output = candidate->dir / "scene.frag.spv";
            project_shader::compile(source_, output, candidate->dir / "glslc.log");
            if (!app_.reload_surface(output.string()))
                throw std::runtime_error("Cannot create the graphics pipeline for scene.frag");
            active_ = std::move(candidate);
        }
        error_.clear();
        return true;
    } catch (const std::exception& e) {
        std::string message = e.what();
        const auto prefix   = source_.parent_path().generic_string() + "/";
        if (message.starts_with(prefix)) message.erase(0, prefix.size());
        while (!message.empty() && message.back() == '\n')
            message.pop_back();
        if (message != error_) std::cerr << "Shader: " << message << '\n';
        error_ = std::move(message);
        return false;
    }
}
}  // namespace editor
