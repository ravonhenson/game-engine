#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <string_view>

#include "assets/cook.h"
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

// Build one runtime file for each source and variant across all exported scenes.
// Inspector models only need geometry, even when the source references missing maps.
struct Cooker {
    assets::Catalog catalog;
    fs::path output;
    bool compress;
    enum class Kind { model, geometry, texture };
    std::map<std::pair<std::string, Kind>, std::string> files;

    void convert(Asset& asset, Kind kind) {
        if (!*asset.path) return;
        auto source = catalog.resolve(asset.path);
        if (!source)
            throw std::runtime_error("Missing or external asset: " + std::string(asset.path));
        auto [entry, added] = files.try_emplace({source->id, kind});
        auto& id            = entry->second;
        if (added) {
            id = "cooked/" + std::to_string(files.size());
            id += kind == Kind::texture ? assets::texture_extension : assets::model_extension;
            std::string error;
            if (!assets::cook(*source, catalog, output / id, compress, error,
                              kind != Kind::geometry))
                throw std::runtime_error(source->id + ": " + error);
            std::cout << source->id << " -> " << id << '\n';
        }
        if (id.size() >= sizeof(asset.path)) throw std::runtime_error("Cooked asset ID too long");
        asset = {};
        std::copy(id.begin(), id.end(), asset.path);
    }

    void convert(MeshRenderer& mesh) {
        if (*mesh.model.path && mesh.materials) {
            convert(mesh.model, Kind::model);
            mesh.texture = {};
        } else {
            convert(mesh.model, Kind::geometry);
            convert(mesh.texture, Kind::texture);
        }
    }
};

void copy_scenes(const Project& project, const fs::path& dest, Cooker* cooker = nullptr) {
    const auto& root = project.root;
    Schema schema;
    register_game(schema);
    fs::copy_file(root / "project.toml", dest / "project.toml");
    for (const auto& scene : project.scenes()) {
        const auto path = dest / scene;
        fs::create_directories(path.parent_path());
        try {
            auto data = decode(read_file(root / scene), schema);
            for (auto& object : data.objects) {
                auto* mesh = object.get<MeshRenderer>("Mesh");
                if (!mesh) continue;
                if (cooker) {
                    cooker->convert(*mesh);
                } else {
                    for (const auto* asset : {mesh->model.path, mesh->texture.path})
                        if (*asset && !fs::is_regular_file(dest / "assets" / asset))
                            throw std::runtime_error("missing assets/" + std::string(asset));
                }
            }
            if (cooker)
                save_file(path, encode(data, schema));
            else if (*scene.begin() != "assets")
                fs::copy_file(root / scene, path);
        } catch (const std::exception& error) {
            throw std::runtime_error(scene.string() + ": " + error.what());
        }
    }
    // Resolve the copied manifest, too. Its startup path must work without source symlinks.
    (void)engine::project::open(dest);
}

void export_shaders(const fs::path& root, const fs::path& dest) {
    const auto shader = root / "shaders/scene.frag";
    fs::create_directories(dest / "shaders");
    for (auto name : {"triangle.vert.spv",
                      "triangle.frag.spv",
                      "scene.vert.spv",
                      "scene.frag.spv",
                      "shadow.vert.spv",
                      "shadow_mask.vert.spv",
                      "shadow_mask.frag.spv",
                      "fullscreen.vert.spv",
                      "tone.frag.spv",
                      "antialias.frag.spv",
                      "cull.comp.spv",
                      "depth.vert.spv",
                      "geometry_cull.comp.spv",
                      "geometry_pack.comp.spv",
                      "probe_rays.comp.spv",
                      "probe_place.comp.spv",
                      "probe_skin.comp.spv",
                      "probe_light.comp.spv",
                      "probe_blend.comp.spv",
                      "pyramid.comp.spv",
                      "clusters.comp.spv",
                      "motion.vert.spv",
                      "motion.frag.spv",
                      "motion_sky.frag.spv",
                      "transparency.frag.spv",
                      "temporal.frag.spv",
                      "temporal_present.frag.spv",
                      "indexed_scene.vert.spv",
                      "indexed_scene.frag.spv",
                      "indexed_shadow_mask.vert.spv",
                      "indexed_shadow_mask.frag.spv",
                      "indexed_depth.vert.spv",
                      "indexed_transparency.frag.spv",
                      "indexed_motion.vert.spv",
                      "indexed_motion.frag.spv"}) {
        const auto output = dest / "shaders" / name;
        fs::copy_file(fs::path(SHADER_DIR) / name, output);
    }
    // The player must know that a project fragment has custom depth coverage.
    if (fs::exists(shader)) project_shader::compile(shader, dest / "shaders/project.frag.spv");
}
}  // namespace

int main(int argc, char** argv) try {
    bool cook = false, compress = true;
    int first = 1;
    while (first < argc && std::string_view(argv[first]).starts_with("--")) {
        const std::string_view option(argv[first++]);
        if (option == "--cook")
            cook = true;
        else if (option == "--rgba")
            compress = false;
        else
            throw std::invalid_argument("Unknown option: " + std::string(option));
    }
    constexpr bool configured = !std::string_view(GAME_PROJECT).empty();
    if (argc - first != (configured ? 1 : 2) || (!cook && !compress))
        throw std::invalid_argument(
            configured ? "Usage: package_game [--cook [--rgba]] NEW_DIRECTORY"
                       : "Usage: package_game [--cook [--rgba]] PROJECT NEW_DIRECTORY");
    const auto project  = engine::project::open(configured ? GAME_PROJECT : argv[first]);
    auto dest           = fs::weakly_canonical(fs::absolute(argv[argc - 1]));
    const auto relative = dest.lexically_relative(project.root);
    if (!relative.empty() && *relative.begin() != "..")
        throw std::invalid_argument("Choose an output directory outside the project");
    if (!dest.has_filename()) dest = dest.parent_path();
    fs::create_directories(dest.parent_path());
    if (!fs::create_directory(dest)) throw std::invalid_argument("Choose a new package directory");
    try {
        if (cook) {
            if (fs::is_symlink(project.root / "assets"))
                throw std::runtime_error("Expected a local assets directory");
            fs::create_directories(dest / "assets/cooked");
            Cooker cooker{assets::Catalog(project.root / "assets"), dest / "assets", compress, {}};
            copy_scenes(project, dest, &cooker);
        } else {
            copy_assets(project.root, dest);
            copy_scenes(project, dest);
        }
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
