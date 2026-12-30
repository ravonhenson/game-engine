#include <iostream>

#include "embedded_fixture.h"
#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                               \
    do {                                                                         \
        if (!(__VA_ARGS__)) {                                                    \
            std::cerr << "Failed line " << __LINE__ << " " #__VA_ARGS__ << "\n"; \
            return 1;                                                            \
        }                                                                        \
    } while (false)

int main() {
    fixture::write(FIXTURE_DIR);
    engine::Engine app;
    CHECK(app.open(320, 240, "Embedded model test", {}, FIXTURE_DIR));
    engine::Input input;
    CHECK(app.poll(input));
    CHECK(app.load_model("broken-map.gltf").empty());
    CHECK(app.asset_error().find("lost.png") != std::string::npos);
    CHECK(app.stats().assets == engine::profile::ResidentAssets{});
    // Only the first color image fits. The data map failure must undo its
    // sibling's upload as well as the primitive, while preserving the budget.
    CHECK(app.load_texture("color.png").id);
    const auto one = app.stats().textures;
    CHECK(one.bytes > 0 && one.levels == 4 && one.payload_bytes == (9 + 4 + 2 + 1) * 4);
    CHECK(!app.set_texture_budget(one.bytes - 1));
    CHECK(app.release_assets() && app.set_texture_budget(one.bytes));
    CHECK(app.load_model("assembly.gltf").empty());
    CHECK(app.asset_error().find("budget exceeded") != std::string::npos);
    CHECK(app.stats().textures.bytes == 0 && app.stats().textures.levels == 0 &&
          app.stats().textures.payload_bytes == 0);
    CHECK(app.stats().textures.budget == one.bytes && app.stats().textures.peak_bytes >= one.bytes);
    CHECK(app.set_texture_budget(UINT64_MAX));
    auto assembly = app.load_model("assembly.gltf");
    CHECK(assembly.size() == 3 && app.asset_error().empty());
    CHECK(assembly[0].mesh == assembly[1].mesh && assembly[0].mesh != assembly[2].mesh);
    CHECK(assembly[0].object_id && assembly[0].object_id != assembly[1].object_id);
    CHECK(assembly[0].mesh.geometry_id && assembly[0].material.material_id);
    CHECK(assembly[0].material.material_id == assembly[1].material.material_id);
    const auto copy = app.load_model("assembly.gltf");
    CHECK(copy.size() == assembly.size() && copy.front().object_id != assembly.front().object_id);
    CHECK(copy.front().mesh.geometry_id == assembly.front().mesh.geometry_id &&
          copy.front().material.material_id == assembly.front().material.material_id);
    CHECK(app.stats().assets.meshes == 2);
    CHECK(assembly[0].matrix()[12] == -1.6f && assembly[1].matrix()[12] == 1.6f);
    CHECK(app.load_mesh("assembly.gltf").id && app.stats().assets.meshes == 3);
    CHECK(app.render({}, assembly));
    CHECK(app.release_assets());
    platform::Pixels reference;
    for (auto name : {"external.gltf", "packed.glb", "inline.gltf"}) {
        const auto before = app.stats().assets;
        auto draws        = app.load_model(name);
        CHECK(draws.size() == 2);
        const auto after = app.stats().assets;
        CHECK(after.images == before.images + 2 && after.texture_sets == before.texture_sets + 1);
        CHECK(draws[0].material.texture == draws[1].material.texture);
        CHECK(app.load_model((std::string("./") + name).c_str()).size() == 2 &&
              app.stats().assets == after);
        CHECK(app.load_model("corrupt.gltf").empty() && app.stats().assets == after);
        CHECK(app.asset_error().find("embedded image 0") != std::string::npos);
        for (auto& draw : draws) {
            draw.position.z        = -3;
            draw.material.emission = 1;
        }
        platform::Pixels image;
        CHECK(app.render({}, draws, {}, {.sun_radiance = {}, .environment = 0, .shadows = false},
                         FIXTURE_DIR "/result.png"));
        CHECK(platform::load_image(FIXTURE_DIR "/result.png", image));
        const auto center = 4 * ((image.height / 2) * image.width + image.width / 2);
        CHECK(image.rgba[center] != image.rgba[center + 2]);
        if (reference.rgba.empty())
            reference = std::move(image);
        else
            CHECK(image.rgba == reference.rgba);
    }
    CHECK(app.load_model("jpeg.gltf").size() == 2);
    CHECK(app.release_assets());
    CHECK(app.load_model("packed.glb").size() == 2 && app.stats().assets.images == 2);
}
