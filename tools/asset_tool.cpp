#include <chrono>
#include <filesystem>
#include <iostream>
#include <set>
#include <string_view>
#include <vector>

#include "assets/cook.h"

namespace {
namespace fs = std::filesystem;
using namespace assets;
void usage() {
    std::cerr << "Usage: asset_tool inspect FILE\n"
                 "       asset_tool cook INPUT OUTPUT.emodel [--rgba] [--geometry]\n"
                 "       asset_tool cook INPUT OUTPUT.etex [--rgba]\n";
}

void describe(const TextureData& texture) {
    constexpr const char* names[] = {"RGBA8", "BC1", "BC3", "BC5"};
    const auto levels             = texture.layout();
    std::cout << texture.width << " x " << texture.height << "   "
              << names[uint32_t(texture.encoding)] << "   " << levels.size() << " levels   "
              << texture.bytes.size() << " bytes";
}

bool inspect(const Source& source, const Catalog& catalog, std::string& error) {
    const auto extension = fs::path(source.filename).extension();
    if (extension == texture_extension || extension == ".png" || extension == ".jpeg" ||
        extension == ".jpg" || extension == ".dds" || extension == ".DDS") {
        TextureData texture;
        if (!read_texture(source.filename, TextureUse::color, false, texture, error)) return false;
        describe(texture);
        std::cout << "\n";
        return true;
    }
    Model model;
    if (!prepare_model(source, catalog, false, model, error)) return false;
    size_t triangles = 0, instances = 0, payload = 0, rgba = 0;
    std::set<const PreparedImage*> seen;
    std::cout << "Scene  " << (model.name.empty() ? "(unnamed)" : model.name) << "\n";
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        const auto& n     = model.nodes[i];
        const auto origin = engine::affine::origin(n.world);
        std::cout << "  [" << i << "] " << n.name << "  parent "
                  << (n.parent == Node::root ? "root" : std::to_string(n.parent)) << "  at "
                  << origin.x << " " << origin.y << " " << origin.z;
        if (n.camera.yfov) std::cout << "  perspective yfov " << n.camera.yfov;
        if (n.count)
            std::cout << "  " << n.mesh_name << "  primitives " << n.first << ".."
                      << (n.first + n.count - 1);
        std::cout << "\n";
        instances += n.count;
        for (uint32_t p = 0; p < n.count; ++p)
            triangles += model[n.first + p].geometry.indices.size() / 3;
    }
    for (size_t i = 0; i < model.size(); ++i) {
        const auto& p = model[i];
        std::cout << "  Primitive " << i << "  "
                  << (p.material_name.empty() ? "(unnamed)" : p.material_name) << "  "
                  << p.geometry.vertices.size() << " vertices  " << p.geometry.indices.size() / 3
                  << " triangles\n";
        if (p.unlit) std::cout << "    Unlit\n";
        if (p.alpha.mode != engine::AlphaMode::opaque) {
            std::cout << "    Alpha "
                      << (p.alpha.mode == engine::AlphaMode::mask ? "mask" : "blend") << "  factor "
                      << p.alpha.factor << "  cutoff " << p.alpha.cutoff << "\n";
        }
        if (p.emissive[0] || p.emissive[1] || p.emissive[2])
            std::cout << "    Emissive RGB  " << p.emissive[0] << " " << p.emissive[1] << " "
                      << p.emissive[2] << "\n";
        for (size_t slot = 0; slot < map_count; ++slot)
            if (auto* image = p.prepared[slot].get()) {
                std::cout << "    " << map_names[slot] << "  image " << image->index << "   ";
                describe(image->texture);
                if (seen.insert(image).second) {
                    payload += image->texture.bytes.size();
                    for (auto level : image->texture.layout())
                        rgba += level.width * level.height * 4;
                } else
                    std::cout << "  shared";
                std::cout << "\n";
            }
    }
    std::cout << "Total  " << model.nodes.size() << " nodes, " << model.size()
              << " unique primitives, " << instances << " draws, " << triangles << " triangles\n"
              << "Textures  " << seen.size() << " unique, " << payload << " bytes (" << rgba
              << " bytes as RGBA8)\n";
    return true;
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3) {
        usage();
        return 2;
    }
    const std::string_view action = argv[1];
    const bool cooking            = action == "cook";
    if ((cooking && argc < 4) || (!cooking && (action != "inspect" || argc != 3))) {
        usage();
        return 2;
    }
    bool compress = true, materials = true;
    for (int i = 4; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--rgba")
            compress = false;
        else if (flag == "--geometry")
            materials = false;
        else {
            usage();
            return 2;
        }
    }
    if (!materials && fs::path(argv[3]).extension() != model_extension)
        throw std::invalid_argument("--geometry requires a model output");
    Catalog catalog;
    auto source = catalog.resolve(argv[2]);
    if (!source) throw std::runtime_error(std::string(argv[2]) + ": file not found");
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    if (cooking) {
        if (fs::path(source->filename).extension() == model_extension ||
            fs::path(source->filename).extension() == texture_extension)
            throw std::invalid_argument("Cook from a source model or image");
        if (!cook(*source, catalog, argv[3], compress, error, materials))
            throw std::runtime_error(error);
        source = catalog.resolve(argv[3]);
        if (!source) throw std::runtime_error("cannot reopen cooked output");
        std::cout << "Wrote " << source->id << " (" << fs::file_size(source->filename)
                  << " bytes)\n";
    }
    if (!inspect(*source, catalog, error)) throw std::runtime_error(error);
    std::cout << "Elapsed  "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count()
              << " ms\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "asset_tool: " << e.what() << "\n";
    return 1;
}
