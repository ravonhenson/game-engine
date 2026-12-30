#include "path_test.h"
#include "world.h"
namespace {
using namespace test;
using namespace engine::trace::detail;
using namespace assets;
using Pixel = std::array<uint8_t, 4>;
auto tex(Pixel p, TextureUse type, bool compress = false) {
    auto image = std::make_shared<PreparedImage>();
    if (compress) {
        std::array<uint8_t, 64> pixels;
        for (unsigned i = 0; i < pixels.size(); ++i)
            pixels[i] = p[i % 4];
        image->texture = prepare_texture(4, 4, type, pixels, true);
    } else
        image->texture = prepare_texture(1, 1, type, p);
    return image;
}

int imported() {
    Model input;
    auto& part    = input.primitives.emplace_back();
    part.geometry = panel();
    for (auto& vertex : part.geometry.vertices)
        vertex.color = {255, 128, 255, 192};
    part.prepared[0] = tex({128, 255, 0, 200}, TextureUse::color);
    part.unlit       = true;
    part.base[0]     = .5f;
    for (unsigned i = 0; i < 2; ++i) {
        auto& n           = input.nodes.emplace_back();
        n.count           = 1;
        n.world           = model_matrix({2.f * i, 0, -2}, {1, 1, 1}, 0);
        n.light.type      = i ? Light::Type::spot : Light::Type::point;
        n.light.intensity = {3, 4, 5};
    }
    input.nodes[0].camera = {test::pi / 2, .01f, 10};
    ModelInfo info;
    auto scene = StaticScene::from_model(std::move(input), info);
    CHECK(scene.meshes.size() == 1 && scene.draws.size() == 2 &&
          scene.draws[0].mesh == scene.draws[1].mesh &&
          scene.draws[0].object_id != scene.draws[1].object_id);
    CHECK(info.triangles == 4 && close(info.min, {-1, -1, -2}) && close(info.max, {3, 1, -2}));
    CHECK(info.views.size() == 1 && close(info.views[0].camera.focal_length, 1));
    CHECK(info.points.size() == 1 && info.spots.size() == 1 &&
          close(info.spots[0].direction, {0, 0, -1}));
    PathTracer renderer(scene);
    renderer.render({}, dark(), center(), 1);
    CHECK(renderer.stats().textures == 1 && renderer.stats().texture_bytes == 4);
    CHECK(close(renderer.image().pixels[0], {.10793025f, 128 / 255.f, 0}));
    scene.draws[0].material.alpha = {AlphaMode::mask, 1, .6f};
    renderer.set_scene(scene);
    renderer.render({}, dark(), center(), 1);
    CHECK(renderer.coverage()[0] == 0);  // 192/255 * 200/255 below cutoff.
    scene.draws[0].material.alpha.cutoff = .5f;
    renderer.set_scene(scene);
    renderer.render({}, dark(), center(), 1);
    CHECK(renderer.coverage()[0] == 1);
    scene.draws[0].material.alpha = {AlphaMode::blend, .75f, .5f};
    renderer.set_scene(scene);
    renderer.render({}, dark(), center(), 16384);
    // The center lands exactly on a shared edge. Stochastic opacity should
    // be identical just inside either triangle, even if winding is reversed.
    const auto onEdge = renderer.coverage()[0];
    CHECK(close(onEdge, .75f * 192 * 200 / (255 * 255), .01f));
    for (const float x : {-.01f, .01f}) {
        Camera side;
        side.position.x = x;
        renderer.render(side, dark(), center(), 16384);
        CHECK(renderer.coverage()[0] == onEdge);
    }
    std::swap(scene.meshes[0].indices[4], scene.meshes[0].indices[5]);
    renderer.set_scene(scene);
    renderer.render({}, dark(), center(), 16384);
    CHECK(renderer.coverage()[0] == onEdge);
    return 0;
}

int maps() {
    Scene scene;
    auto& d             = add(scene, -1);
    d.material.metallic = .75f;
    d.material.tiling   = 2;
    d.material.emissive = {1, 2, 3};
    d.material.emission = .5f;
    PreparedMaps images{};
    images[0] = tex({255, 0, 0, 255}, TextureUse::color, true);
    images[1] = tex({204, 128, 228, 255}, TextureUse::normal, true);
    images[2] = tex({128, 64, 170, 255}, TextureUse::data);
    images[3] = tex({0, 0, 0, 255}, TextureUse::data);
    images[4] = tex({0, 255, 0, 190}, TextureUse::color, true);
    CHECK(images[0]->texture.encoding == Encoding::bc1 &&
          images[1]->texture.encoding == Encoding::bc5 &&
          images[4]->texture.encoding == Encoding::bc3);
    d.material.texture = scene.add_texture(images);
    Stats stats;
    World world(std::move(scene), stats);
    CHECK(stats.textures == 4 && !stats.notes.empty());
    Sampler random{3};
    Hit hit;
    CHECK(world.intersect({{}, {0, 0, -1}}, 2, random, hit));
    auto s = shade(hit, {0, 0, 1});
    CHECK(close(s.normal, {.6f, 0, .8f}, .005f));
    CHECK(close(s.roughness, 64 / 255.f));
    CHECK(close(s.diffuse, {.5f, 0, 0}));
    CHECK(close(s.f0, {.52f, .02f, .02f}));
    CHECK(close(emitted(hit), {.5f, 2, 0}));
    CHECK(world.instances[0].maps[1]->xy);
    return 0;
}
int blockers() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    auto& blocker                    = add(scene, 1, 200);
    blocker.material.alpha           = {AlphaMode::mask, 1, .5f};
    scene.panorama                   = {1, 1, {white}};
    Lighting light                   = dark();
    light.sun_radiance               = white;
    light.environment                = 1;
    PathTracer tracer(scene);
    tracer.render({}, light, center(), 32768);
    CHECK(tracer.image(Layer::direct).pixels[0] == Vec3{});
    CHECK(tracer.image(Layer::environment).pixels[0].x < .0001f);
    CHECK(close(tracer.image(Layer::unoccluded_sky).pixels[0].x, 1 - std::log(2.f), .004f));
    blocker.material.alpha.factor = .2f;
    tracer.set_scene(scene);
    tracer.render({}, light, center(), 8192);
    CHECK(close(tracer.image(Layer::direct).pixels[0].x, 1 / (4 * test::pi)));
    CHECK(tracer.image(Layer::environment).pixels == tracer.image(Layer::unoccluded_sky).pixels);
    blocker.material.alpha.factor = 1;
    blocker.cast_shadows          = false;
    // Both continuous MIS techniques must still find this blocker on the
    // way to the sky, even with the delta-light shadow toggle disabled.
    tracer.set_scene(scene);
    tracer.render({}, light, center(), 8192);
    CHECK(tracer.image(Layer::environment).pixels[0].x < .0001f);
    tracer.set_scene(scene);
    tracer.render({}, dark(), center(), 1);
    light.environment = 0;
    tracer.render({}, light, center(), 1);
    CHECK(close(tracer.image(Layer::direct).pixels[0].x, 1 / (4 * test::pi)));
    return 0;
}
}  // namespace
int main() {
    return imported() || maps() || blockers();
}
