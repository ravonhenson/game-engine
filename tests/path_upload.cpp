#include "engine/engine.h"
#include "path_test.h"

int main() {
    using namespace test;
    Engine app;
    CHECK(app.open(160, 96, "Shared reference scene"));
    Scene scene;
    auto red   = std::make_shared<assets::PreparedImage>(),
         green = std::make_shared<assets::PreparedImage>();
    // Different model files can give two distinct images the same local index.
    red->index = green->index = 0;
    red->texture              = assets::prepare_texture(1, 1, assets::TextureUse::color,
                                                        std::array<uint8_t, 4>{255, 0, 0, 255});
    green->texture            = assets::prepare_texture(1, 1, assets::TextureUse::color,
                                                        std::array<uint8_t, 4>{0, 255, 0, 255});
    auto left                 = scene.add_texture({red});
    auto right                = scene.add_texture({green});
    auto repeat               = scene.add_texture({red});
    for (int i = 0; i < 3; ++i) {
        auto& draw            = add(scene, -2, .5f);
        draw.material.unlit   = true;
        draw.position.x       = (i - 1) * 1.25f;
        draw.material.texture = i == 0 ? left : i == 1 ? right : repeat;
        draw.object_id        = ObjectId::create();
    }
    const auto before = app.stats().assets;
    CHECK(app.set_texture_budget(0));
    CHECK(app.upload_scene(scene).empty() && app.stats().assets == before &&
          !app.asset_error().empty());
    CHECK(app.set_texture_budget(UINT64_MAX));
    auto result = app.upload_scene(scene);
    CHECK(result.size() == 3 && app.asset_error().empty());
    const auto loaded = app.stats().assets;
    CHECK(loaded.meshes == before.meshes + 1 && loaded.images == before.images + 2 &&
          loaded.texture_sets == before.texture_sets + 2);
    CHECK(result[0].mesh == result[1].mesh &&
          result[0].material.texture == result[2].material.texture);
    CHECK(result[1].object_id == scene.draws[1].object_id &&
          result[0].material.texture != result[1].material.texture);
    auto invalid           = scene;
    invalid.textures[1][2] = red;  // Wrong color space after the first allocation.
    CHECK(app.upload_scene(invalid).empty() && app.stats().assets == loaded);
    invalid               = scene;
    invalid.draws[0].mesh = result[0].mesh;
    CHECK(app.upload_scene(invalid).empty() && app.stats().assets == loaded);
    invalid                          = scene;
    invalid.meshes[0].indices.back() = 999;
    CHECK(app.upload_scene(invalid).empty() && app.stats().assets == loaded);
    Lighting light     = dark();
    light.antialiasing = false;
    HdrImage hdr;
    CHECK(app.render({}, result, {}, light, nullptr, {}, &hdr));
    PathTracer tracer(std::move(scene));
    tracer.render({}, light, {hdr.width, hdr.height, 4, 0, 1}, 1);
    auto reference = tracer.image();
    for (size_t i = 0; i < reference.pixels.size(); ++i)
        CHECK(close(reference.pixels[i],
                    {hdr.rgba[4 * i], hdr.rgba[4 * i + 1], hdr.rgba[4 * i + 2]}));
    CHECK(app.release_assets());
    return 0;
}
