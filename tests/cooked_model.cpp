#include <cmath>
#include <iostream>

#include "assets/cook.h"
#include "embedded_fixture.h"
#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                                            \
    do {                                                                                      \
        if (!(__VA_ARGS__)) {                                                                 \
            std::cerr << "cook line " << __LINE__ << ": " #__VA_ARGS__ "\n" << error << "\n"; \
            return 1;                                                                         \
        }                                                                                     \
    } while (false)
namespace fs = std::filesystem;
static std::string bytes(const fs::path& name) {
    std::ifstream file(name, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
int main() {
    std::string error;
    using namespace assets;
    const fs::path root = FIXTURE_DIR, prepared = root / "prepared";
    fixture::write(root);
    fs::create_directories(prepared);
    const Catalog catalog(root), source(ASSET_DIR);
    const auto bake = [&](const Catalog& from, const char* name, const char* target,
                          bool compress = true) {
        const auto file = from.resolve(name);
        return file && cook(*file, from, prepared / target, compress, error);
    };
    CHECK(bake(catalog, "assembly.gltf", "assembly.emodel"));
    CHECK(bake(catalog, "packed.glb", "packed.emodel"));
    CHECK(bake(catalog, "inline.gltf", "inline.emodel"));
    CHECK(bytes(prepared / "packed.emodel") == bytes(prepared / "inline.emodel"));
    const auto expected = bytes(prepared / "assembly.emodel");
    CHECK(!bake(catalog, "broken-map.gltf", "assembly.emodel") &&
          error.find("lost.png") != std::string::npos);
    CHECK(bytes(prepared / "assembly.emodel") == expected);
    CHECK(bake(source, "gatehouse/gate.gltf", "gate.emodel"));
    CHECK(bake(source, "gatehouse/gate.gltf", "lossless.emodel", false));
    CHECK(bake(source, "tile.png", "tile.etex"));
    CHECK(fs::file_size(prepared / "gate.emodel") < fs::file_size(prepared / "lossless.emodel"));

    // Only the cooked directory is in the catalog. No copies of PNGs or accessors.
    Library library(prepared);
    const auto loaded = library.model("assembly.emodel");
    CHECK(loaded && loaded->nodes.size() == 5 && loaded->nodes[2].world[12] == 1.6f);
    CHECK(loaded->front().prepared[0] &&
          loaded->front().prepared[2] == loaded->front().prepared[3]);
    CHECK(library.mesh("assembly.emodel")->vertices.size() == 9);
    const auto gate = library.model("gate.emodel");
    CHECK(gate && gate->size() == 7 &&
          gate->front().prepared[0]->texture.encoding == Encoding::bc1);
    CHECK(gate->front().prepared[1]->texture.encoding == Encoding::bc5);
    CHECK(gate->front().prepared[2]->texture.encoding == Encoding::rgba8);
    Model prior;
    prior.name = "retained";
    for (auto mode : {0, 1, 2, 3}) {
        auto bad = expected;
        if (mode == 0) bad.resize(expected.size() - 1);
        if (mode == 1) bad[4] = char(99);
        if (mode == 2) bad.back() = char(255);
        if (mode == 3) bad.push_back('x');
        std::ofstream(prepared / "bad.emodel", std::ios::binary) << bad;
        CHECK(!read_cooked(prepared / "bad.emodel", prior, error) && prior.name == "retained");
        CHECK(error.find("bad.emodel") != std::string::npos);
    }

    engine::Engine app;
    CHECK(app.open(960, 600, "Cooked model comparison"));
    engine::Input input;
    CHECK(app.poll(input));
    CHECK(bake(catalog, "camera.gltf", "camera.emodel"));
    engine::LightId previousLight{};
    // Place a neutral receiver downstream of the imported spotlight.
    // The source and cooked cones must reach it with identical radiance.
    const engine::Draw receiver{
        app.load_mesh(ASSET_DIR "block.gltf"), {app.white_texture()}, {1.6f, 0, -8}};
    const engine::Camera observer{{1.6f, 0, -4}};
    engine::HdrImage lit;
    float referenceBlue{};
    for (const auto& file : {root / "camera.gltf", prepared / "camera.emodel"}) {
        for (int iteration = 0; iteration < 2; ++iteration) {
            engine::ModelInfo info;
            CHECK(app.load_model(file.string().c_str(), &info).size() == 3);
            CHECK(info.views.size() == 1 && info.views[0].name == "Left" && info.triangles == 3);
            CHECK(info.points.size() == 1 && info.points[0].intensity == engine::Vec3{4, 8, 0} &&
                  info.points[0].range == 5);
            CHECK(info.points[0].position == info.views[0].camera.position);
            CHECK(info.points[0].light_id && info.points[0].light_id != previousLight);
            CHECK(info.spots.size() == 1);
            const auto& spot = info.spots.front();
            CHECK(spot.light_id && spot.light_id != info.points[0].light_id && spot.range == 0);
            CHECK(spot.position == engine::Vec3{1.6f, 0, -5} &&
                  spot.direction == engine::Vec3{0, 0, -1});
            CHECK(spot.inner_angle == .2f && spot.outer_angle == .4f && spot.intensity.x == 6);
            if (!iteration) {
                engine::Lighting rig{.sun_radiance = {},
                                     .environment  = 0,
                                     .shadows      = false,
                                     .points       = info.points,
                                     .spots        = info.spots,
                                     .light_mode   = engine::LightMode::clustered};
                CHECK(app.render(observer, {&receiver, 1}, {}, rig, nullptr, {}, &lit));
                const auto index = 4 * ((lit.height / 2) * lit.width + lit.width / 2) + 2;
                const auto blue  = lit.rgba.at(index);
                CHECK(blue > .1f && (!referenceBlue || blue == referenceBlue));
                referenceBlue = blue;
                rig.spots     = {};
                CHECK(app.render(observer, {&receiver, 1}, {}, rig, nullptr, {}, &lit));
                CHECK(lit.rgba.at(index) == 0);
            }
            previousLight   = info.points[0].light_id;
            const auto& eye = info.views[0].camera;
            CHECK(eye.position == engine::Vec3{-1.6f, 0, -5} && eye.nearest == .125f &&
                  eye.farthest == 80);
            CHECK(std::abs(eye.focal_length - 1.f / std::tan(.5f)) < 1e-5f);
            CHECK(info.min.x < -1.6f && info.max.x > 1.6f);
        }
    }
    CHECK(app.release_assets());
    CHECK(bake(catalog, "colors.gltf", "colors.emodel"));
    // In darkness only the unlit blue vertex color and red emissive texture can show.
    auto paint = app.load_model((root / "colors.gltf").string().c_str());
    CHECK(paint.size() == 2 && paint[0].material.vertex_colors && paint[0].material.unlit);
    CHECK(paint[1].material.emissive == engine::Vec3{2, 0, 0});
    const engine::Lighting dark{.sun_radiance = {}, .environment = 0, .shadows = false};
    auto render = [&](const auto& parts, const char* filename, platform::Pixels& pixels) {
        const auto path = (root / filename).string();
        return app.render({}, parts, {}, dark, path.c_str()) &&
               platform::load_image(path.c_str(), pixels);
    };
    platform::Pixels original, cooked, overrideColor;
    CHECK(render(paint, "color-source.png", original));
    auto ready = app.load_model((prepared / "colors.emodel").string().c_str());
    CHECK(ready.size() == 2 && render(ready, "color-cooked.png", cooked));
    CHECK(original.rgba == cooked.rgba);
    ready[0].material.vertex_colors = false;
    ready[1].material.texture       = app.white_texture();
    CHECK(render(ready, "color-reference.png", overrideColor));
    size_t blue = 0, red = 0;
    for (size_t i = 0; i < original.rgba.size(); i += 4) {
        const auto* rgb = original.rgba.data() + i;
        if (rgb[2] > 120 && rgb[0] < 10 && overrideColor.rgba[i] > 120) ++blue;
        if (rgb[0] > 25 && rgb[1] < 10 && overrideColor.rgba[i] > rgb[0] + 5) ++red;
    }
    CHECK(blue > 1000 && red > 1000);
    CHECK(app.release_assets());
    using engine::Camera;
    Camera camera{{0, 2.6f, 7.2f}, 0, .035f};
    engine::Lighting light{{-.85f, 1, .55f}, {5.4f, 4.35f, 3.3f}, .85f, 1};
    auto capture = [&](const fs::path& name, const char* file, platform::Pixels& image) {
        if (!app.release_assets()) return false;
        const auto before = app.stats().uploads;
        const auto draws  = app.load_model(name.string().c_str());
        if (draws.size() != 7) {
            error = app.asset_error();
            return false;
        }
        const auto path = (root / file).string();
        if (app.stats().uploads.batches != before.batches ||
            !app.render(camera, draws, {}, light, path.c_str()))
            return false;
        const auto sent = app.stats().uploads;
        if (sent.batches != before.batches + 1 || sent.images != before.images + 3 ||
            sent.meshes != before.meshes + 7 || sent.bytes <= before.bytes) {
            error = "Expected a single upload batch with seven meshes and three images";
            return false;
        }
        return app.render(camera, draws, {}, light) &&
               app.stats().uploads.batches == sent.batches &&
               platform::load_image(path.c_str(), image);
    };
    platform::Pixels raw, lossless, compressed;
    CHECK(capture(ASSET_DIR "gatehouse/gate.gltf", "source.png", raw));
    const auto baseline = app.stats().textures;
    CHECK(baseline.levels == 27 && baseline.payload_bytes == baseline.rgba_bytes);
    CHECK(capture(prepared / "lossless.emodel", "rgba.png", lossless));
    CHECK(raw.rgba == lossless.rgba);
    CHECK(capture(prepared / "gate.emodel", "compressed.png", compressed));
    const auto stats = app.stats().textures;
    CHECK(compressed.rgba.size() == raw.rgba.size() && stats.levels == 27);
    double errorSum = 0;
    for (size_t i = 0; i < raw.rgba.size(); ++i)
        errorSum += std::abs(int(raw.rgba[i]) - int(compressed.rgba[i]));
    const double mean = errorSum / (raw.width * raw.height * 3.);
    std::cout << "RGB mean absolute error " << mean << "/255, GPU allocations " << baseline.bytes
              << " -> " << stats.bytes << " bytes, payload " << stats.payload_bytes
              << " bytes, BC images " << stats.compressed_images << "\n";
    CHECK(mean < 4.);
    if (stats.compressed_images) CHECK(stats.payload_bytes < baseline.payload_bytes);
    CHECK(app.load_texture((prepared / "tile.etex").string().c_str()).id);
    CHECK(app.load_model((prepared / "assembly.emodel").string().c_str()).size() == 3);
    CHECK(app.load_model((prepared / "bad.emodel").string().c_str()).empty());
    CHECK(app.asset_error().find("trailing") != std::string::npos);
    CHECK(app.release_assets() && !app.stats().textures.bytes &&
          !app.stats().textures.compressed_images);
}
