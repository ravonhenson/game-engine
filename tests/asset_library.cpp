#include <iostream>

#include "assets/library.h"
#include "embedded_fixture.h"

#define CHECK(...)                                                             \
    do {                                                                       \
        if (!(__VA_ARGS__)) {                                                  \
            std::cerr << "assets line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                          \
        }                                                                      \
    } while (false)

int main() {
    using namespace assets;
    fixture::write(FIXTURE_DIR);
    Library embedded(FIXTURE_DIR);
    CHECK(!embedded.model("invalid.gltf"));
    CHECK(embedded.last_error().find("embedded") != std::string::npos);
    for (const auto& [file, why] : {std::pair{"points.gltf", "triangulate"},
                                    {"missing.gltf", "unavailable.bin"},
                                    {"required.gltf", "KHR_materials_volume"},
                                    {"short.gltf", "byteLength"},
                                    {"matrix-trs.gltf", "matrix or translation"},
                                    {"singular.gltf", "singular"},
                                    {"broken-map.gltf", "lost.png"},
                                    {"uv.gltf", "TEXCOORD_0"}}) {
        CHECK(!embedded.model(file));
        CHECK(embedded.last_error().find(file) != std::string::npos &&
              embedded.last_error().find(why) != std::string::npos);
    }
    const auto alpha = embedded.model("alpha.gltf");
    CHECK(alpha && alpha->front().alpha.mode == engine::AlphaMode::blend);
    CHECK(embedded.mesh("required.gltf"));
    CHECK(!embedded.model("broken-map.gltf") &&
          embedded.last_error().find("base color") != std::string::npos);
    const auto colors = embedded.model("colors.gltf");
    CHECK(colors && colors->size() == 2 && colors->front().unlit);
    CHECK(colors->front().geometry.vertices[0].color == std::array<uint8_t, 4>{0, 0, 255, 255});
    CHECK(colors->back().emissive[0] == 2 && colors->back().maps[4] == "color.png");
    const auto scene = embedded.model("assembly.gltf");
    CHECK(scene && embedded.last_error().empty() && scene->name == "Assembly");
    CHECK(scene->size() == 2 && scene->nodes.size() == 5);
    const auto& nodes = scene->nodes;
    CHECK(nodes[0].parent == Node::root && nodes[4].parent == 3 && nodes[3].parent == 0);
    CHECK(nodes[1].mesh_name == "Flag" && nodes[1].first == nodes[2].first && nodes[1].count == 1);
    CHECK(nodes[4].mesh_name == "Plate" && nodes[4].first == 1);
    const auto merged = embedded.mesh("assembly.gltf");
    CHECK(merged && merged->vertices.size() == 9 && merged->indices.size() == 9);
    CHECK(std::abs(merged->vertices[0].position[0] + 2.2f) < 1e-5f &&
          merged->vertices[0].position[2] == -5);
    CHECK(merged->indices[4] == 5 && merged->indices[5] == 4);
    CHECK(std::abs(merged->vertices[6].position[0] - .6f) < 1e-5f &&
          std::abs(merged->vertices[6].position[1] + .5f) < 1e-5f);
    CHECK(merged->vertices[6].normal[2] == 1);
    CHECK(embedded.mesh("broken-map.gltf"));  // geometry-only imports need no material files
    auto packed      = embedded.model("packed.glb");
    auto inlineImage = embedded.model("inline.gltf");
    CHECK(packed && inlineImage && packed->size() == 2 && inlineImage->size() == 2);
    embedded.clear();
    const auto& image = packed->front().embedded[0];
    CHECK(image && image->mime == "image/png" && image->index == 0);
    CHECK(packed->front().maps[0].empty() && image == packed->back().embedded[2] &&
          image == packed->front().embedded[3]);
    CHECK(inlineImage->front().embedded[0] &&
          image->bytes == inlineImage->front().embedded[0]->bytes);
    Catalog catalog(ASSET_DIR);
    auto block = catalog.resolve("gatehouse/../block.gltf");
    CHECK(block && block->id == "block.gltf");
    auto alias = catalog.resolve(block->id);
    CHECK(alias && alias->filename == block->filename);
    CHECK(!catalog.resolve("") && !catalog.resolve("gatehouse"));
    CHECK(!catalog.resolve("../CMakeLists.txt") && !catalog.resolve(block->filename));
    CHECK(!catalog.resolve(std::string_view{"block.gltf\0other", 16}));
    std::weak_ptr<const Geometry> expired;
    std::shared_ptr<const Library::Model> retained;
    {
        Library library(ASSET_DIR);
        CHECK(!library.mesh("missing.gltf") && !library.model("stone.png"));
        auto mesh = library.mesh("block.gltf");
        CHECK(mesh && !mesh->vertices.empty() && mesh == library.mesh("./block.gltf"));
        expired = mesh;
        mesh.reset();
        CHECK(!expired.expired());
        retained = library.model("gatehouse/gate.gltf");
        CHECK(retained && retained->size() == 7 &&
              retained == library.model("./gatehouse/gate.gltf"));
        CHECK(retained->front().maps[0] == "gatehouse/ashlar.png");
        const auto merged = library.mesh("gatehouse/gate.gltf");
        CHECK(merged && merged->vertices.size() > retained->front().geometry.vertices.size());
        library.clear();
        CHECK(expired.expired());
        auto fresh = library.model("gatehouse/gate.gltf");
        CHECK(fresh && fresh != retained && fresh->size() == retained->size());
    }
    CHECK(!retained->front().geometry.vertices.empty());
}
