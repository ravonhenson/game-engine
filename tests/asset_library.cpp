#include <iostream>

#include "assets/library.h"

#define CHECK(...)                                                             \
    do {                                                                       \
        if (!(__VA_ARGS__)) {                                                  \
            std::cerr << "assets line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                          \
        }                                                                      \
    } while (false)

int main() {
    using namespace assets;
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
