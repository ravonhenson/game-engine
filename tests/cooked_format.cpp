#include <fstream>
#include <iostream>
#include <limits>

#include "assets/cooked.h"
#include "assets/library.h"

#define CHECK(...)                                                                   \
    do {                                                                             \
        if (!(__VA_ARGS__)) {                                                        \
            std::cerr << "cooked format line " << __LINE__ << ": " #__VA_ARGS__ "\n" \
                      << error << "\n";                                              \
            return 1;                                                                \
        }                                                                            \
    } while (false)

int main() {
    namespace fs = std::filesystem;
    using namespace assets;
    const fs::path folder = FIXTURE_DIR;
    fs::create_directories(folder);
    const auto file = folder / "unit.emodel";
    const auto map  = folder / "unit.etex";
    std::string error;

    Model model;
    model.name          = "Two instances";
    auto& p             = model.primitives.emplace_back();
    p.geometry.vertices = {{{0, 0, 0}, {0, 0, 1}}, {{1, 0, 0}, {0, 0, 1}}, {{0, 1, 0}, {0, 0, 1}}};
    p.geometry.indices  = {0, 1, 2};
    p.emissive[0]       = 1.75f;
    auto image          = std::make_shared<PreparedImage>();
    image->texture =
        prepare_texture(5, 7, TextureUse::color, std::vector<uint8_t>(5 * 7 * 4, 255), true);
    p.prepared[0] = p.prepared[4] = image;
    model.nodes.push_back({.name = "parent", .count = 1});
    model.nodes.front().light = {Light::Type::spot, {4, 3, 2}, 8, .25f, .5f};
    auto& n                   = model.nodes.emplace_back();
    n.name                    = "child";
    n.parent                  = 0;
    n.count                   = 1;
    n.local[12]               = 2;
    n.camera                  = {1.1f, .1f, 200.f};
    n.light                   = {Light::Type::directional, {1, .75f, .5f}, 0};
    p.alpha                   = {engine::AlphaMode::mask, .7f, .4f};
    CHECK(write_cooked(file, model, error) && write_cooked(map, image->texture, error));
    TextureData loaded;
    CHECK(read_cooked(map, loaded, error) && loaded.bytes == image->texture.bytes &&
          loaded.encoding == Encoding::bc1);

    // Writer-side errors leave the existing asset usable and release the temporary file.
    p.geometry.indices.back() = 123;
    CHECK(!write_cooked(file, model, error) && error.find("triangle index") != std::string::npos);
    p.geometry.indices.back() = 2;
    p.roughness               = std::numeric_limits<float>::quiet_NaN();
    CHECK(!write_cooked(file, model, error) && error.find("material") != std::string::npos);
    p.roughness                     = .5f;
    model.nodes.front().light.inner = .5f;
    CHECK(!write_cooked(file, model, error) && error.find("punctual") != std::string::npos);
    model.nodes.front().light.inner = .25f;
    n.camera.zfar                   = .01f;
    CHECK(!write_cooked(file, model, error) && error.find("perspective") != std::string::npos);
    n.camera.zfar  = 200;
    p.alpha.factor = -1;
    CHECK(!write_cooked(file, model, error) && error.find("alpha") != std::string::npos);
    p.alpha.factor = .7f;
    n.local[0]     = 0;
    CHECK(!write_cooked(file, model, error) && error.find("singular") != std::string::npos);
    n.local[0] = 1;
    n.parent   = 1;
    CHECK(!write_cooked(file, model, error) && error.find("parent") != std::string::npos);
    n.parent      = 0;
    p.prepared[1] = image;
    CHECK(!write_cooked(file, model, error) && error.find("slot") != std::string::npos);
    p.prepared[1].reset();
    model.primitives.emplace_back();
    CHECK(!write_cooked(file, model, error) && error.find("unreferenced") != std::string::npos);

    Library library(folder);
    auto copy = library.model("unit.emodel");
    CHECK(copy && copy->name == model.name && copy->nodes[1].world[12] == 2);
    const auto& spot = copy->nodes.front().light;
    CHECK(spot.type == Light::Type::spot && spot.range == 8 && spot.inner == .25f &&
          spot.outer == .5f);
    const auto& part = copy->front();
    CHECK(part.roughness == 1 && part.emissive[0] == 1.75f);
    CHECK(part.alpha.mode == engine::AlphaMode::mask && part.alpha.factor == .7f &&
          part.alpha.cutoff == .4f);
    CHECK(copy->nodes[1].camera.yfov == 1.1f && copy->nodes[1].camera.znear == .1f &&
          copy->nodes[1].camera.zfar == 200);
    CHECK(copy->nodes[1].light.type == Light::Type::directional &&
          copy->nodes[1].light.intensity.y == .75f);
    CHECK(part.prepared[0] == part.prepared[4] && part.prepared[0]->texture.bytes == loaded.bytes);
    auto mesh = library.mesh("unit.emodel");
    CHECK(mesh && mesh->vertices.size() == 6 && mesh->vertices[4].position[0] == 3);
    library.clear();
    CHECK(copy->front().geometry.indices.back() == 2);
    Model geometry;
    CHECK(read_cooked(file, geometry, error, false) && error.empty());
    CHECK(!geometry.front().prepared[0] && !geometry.front().prepared[4]);
    const auto unrelated = folder / "unrelated.etex";
    std::ofstream(unrelated, std::ios::binary) << "other";
    CHECK(!write_cooked(unrelated, loaded, error) && fs::file_size(unrelated) == 5);
    CHECK(!read_cooked(unrelated, loaded, error) && loaded.bytes == image->texture.bytes);
    fs::resize_file(map, fs::file_size(map) - 1);
    CHECK(!read_cooked(map, loaded, error) && error.find("mip chain") != std::string::npos);
    CHECK(write_cooked(map, loaded, error));
    for (const auto& entry : fs::directory_iterator(folder))
        CHECK(entry.path().filename().string().find(".tmp-") == std::string::npos);
}
