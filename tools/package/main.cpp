#include <filesystem>
#include <iostream>
#include <string_view>

#include "module.h"
#include "surface_compiler.h"

namespace {
namespace fs = std::filesystem;
using namespace engine::project;

void copy_assets(const fs::path& root, const fs::path& dest) {
    const auto assets = root / "assets";
    if (fs::is_symlink(assets)) throw std::runtime_error("Expected a local assets directory");
    fs::create_directory(dest / "assets");
    for (const auto& entry : fs::recursive_directory_iterator(assets)) {
        const auto& path  = entry.path();
        const auto target = dest / path.lexically_relative(root);
        if (entry.is_symlink() || !(entry.is_directory() || entry.is_regular_file()))
            throw std::runtime_error("Expected a local asset file or directory: " + path.string());
        if (entry.is_directory()) {
            if (fs::equivalent(path, dest)) throw std::runtime_error("Export outside assets/");
            fs::create_directory(target);
        } else {
            fs::copy_file(path, target);
        }
    }
}

void copy_scenes(const Project& project, const fs::path& dest) {
    const auto& root = project.root;
    Schema schema;
    register_game(schema);
    fs::copy_file(root / "project.toml", dest / "project.toml");
    for (const auto& scene : project.scenes()) {
        const auto path = dest / scene;
        fs::create_directories(path.parent_path());
        if (*scene.begin() != "assets") fs::copy_file(root / scene, path);
        Scene data;
        try {
            data = decode(read_file(path), schema);
        } catch (const std::invalid_argument& error) {
            throw std::invalid_argument(scene.string() + ": " + error.what());
        }
        for (const auto& object : data.objects) {
            const auto* mesh = object.get<MeshRenderer>("Mesh");
            if (!mesh) continue;
            for (const auto* asset : {mesh->model.path, mesh->texture.path})
                if (*asset && !fs::is_regular_file(dest / "assets" / asset))
                    throw std::runtime_error(scene.string() + ": missing assets/" + asset);
        }
    }
    // Resolve the copied manifest, too. Its startup path must work without source symlinks.
    (void)engine::project::open(dest);
}

void export_shaders(const fs::path& root, const fs::path& dest) {
    const auto shader = root / "shaders/scene.frag";
    fs::create_directories(dest / "shaders");
    for (auto name : {"triangle.vert.spv", "triangle.frag.spv", "scene.vert.spv", "scene.frag.spv",
                      "shadow.vert.spv", "fullscreen.vert.spv", "tone.frag.spv", "cull.comp.spv"}) {
        const auto output = dest / "shaders" / name;
        if (std::string_view(name) == "scene.frag.spv" && fs::exists(shader))
            project_shader::compile(shader, output);
        else
            fs::copy_file(fs::path(SHADER_DIR) / name, output);
    }
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 2) throw std::invalid_argument("Usage: package_game NEW_DIRECTORY");
    const auto project = engine::project::open(GAME_PROJECT);
    auto dest          = fs::absolute(argv[1]);
    if (!dest.has_filename()) dest = dest.parent_path();
    fs::create_directories(dest.parent_path());
    if (!fs::create_directory(dest)) throw std::invalid_argument("Choose a new package directory");
    try {
        copy_assets(project.root, dest);
        copy_scenes(project, dest);
        export_shaders(project.root, dest);
        fs::copy_file(PLAYER, dest / fs::path(PLAYER).filename());
    } catch (...) {
        std::error_code ec;
        fs::remove_all(dest, ec);
        throw;
    }
    std::cout << "Packaged " << project.name << " in " << dest << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "package_game: " << e.what() << '\n';
    return 1;
}
