#include <filesystem>
#include <iostream>
#include <string>
#include <type_traits>

#include "embedded_fixture.h"
#include "engine/engine.h"

namespace {
using namespace engine;
static_assert(std::is_trivially_copyable_v<Draw>);

#define CHECK(...)                                                                         \
    do {                                                                                   \
        if (!(__VA_ARGS__)) {                                                              \
            std::cerr << "Asset check failed at line " << __LINE__ << ": " << #__VA_ARGS__ \
                      << '\n';                                                             \
            return false;                                                                  \
        }                                                                                  \
    } while (false)

bool sameResidency(const profile::RendererStats& a, const profile::RendererStats& b) {
    return a.assets == b.assets && a.device_memory.live == b.device_memory.live &&
           a.device_memory.bytes == b.device_memory.bytes;
}

bool breakers(Engine& app) {
    // Only the seven source models. Every primitive can use the same white descriptor.
    const auto before = app.stats();
    auto load         = [&]() {
        size_t count = 0;
        for (const char* name : {"windward/courtyard", "windward/guard", "zine/jacket",
                                 "zine/helmet", "zine/crest", "zine/shield", "zine/axe"}) {
            const auto path = std::string(ASSET_DIR) + name + ".gltf";
            count += app.load_model(path.c_str()).size();
        }
        return count;
    };
    CHECK(load() == 72);
    const auto first = app.stats();
    CHECK(first.assets == profile::ResidentAssets{72, 0, 1});
    CHECK(load() == 72);
    const auto second = app.stats();
    CHECK(sameResidency(first, second));
    CHECK(first.device_memory.count == second.device_memory.count);
    std::cout << "Breakers device allocations: first="
              << first.device_memory.count - before.device_memory.count
              << " repeat=" << second.device_memory.count - first.device_memory.count
              << " live=" << second.device_memory.live - before.device_memory.live << '\n';
    return true;
}

bool rejectsOldHandles(Engine& app, Draw old, Draw fresh) {
    // The same slots have already been filled with different assets.
    CHECK(old.mesh.id == fresh.mesh.id && old.material.texture.id == fresh.material.texture.id);
    const auto frames = app.stats().submitted;
    auto invalid      = fresh;
    invalid.mesh      = old.mesh;
    CHECK(!app.render({}, {&invalid, 1}));
    invalid                  = fresh;
    invalid.material.texture = old.material.texture;
    CHECK(!app.render({}, {&invalid, 1}));
    CHECK(app.stats().submitted == frames);
    CHECK(app.render({}, {&fresh, 1}));
    return true;
}

bool reuse(Draw& previous) {
    Engine app;
    CHECK(!app.release_assets());
    CHECK(app.open(480, 320, "Shared assets"));
    const auto empty = app.stats();
    CHECK(!app.load_mesh(nullptr).id && !app.load_texture("").id);
    CHECK(app.load_model(ASSET_DIR "missing.gltf").empty());
    CHECK(sameResidency(empty, app.stats()));

    const auto block  = app.load_mesh(ASSET_DIR "block.gltf");
    const auto ashlar = app.load_texture(ASSET_DIR "gatehouse/ashlar.png");
    CHECK(block.id && ashlar.id);
    const auto first = app.stats();
    CHECK(app.load_mesh(ASSET_DIR "gatehouse/../block.gltf") == block);
    CHECK(app.load_texture(ASSET_DIR "gatehouse/./ashlar.png") == ashlar);
    CHECK(app.stats().device_memory.count == first.device_memory.count);

    auto gate = app.load_model(ASSET_DIR "gatehouse/gate.gltf");
    CHECK(gate.size() == 7);
    // Base color shares ashlar. Metallic-roughness and occlusion share one linear image.
    CHECK(app.stats().assets == profile::ResidentAssets{8, 3, 3});
    CHECK(gate[0].material.texture != ashlar);
    const auto initial         = app.stats();
    gate[0].position.x         = 99;
    gate[0].material.roughness = .05f;
    const auto copy            = app.load_model(ASSET_DIR "./gatehouse/gate.gltf");
    CHECK(copy.size() == gate.size() && copy[0].mesh == gate[0].mesh);
    CHECK(copy[0].material.texture == gate[0].material.texture);
    CHECK(copy[0].position.x == 0 && copy[0].material.roughness == 1);
    CHECK(app.stats().device_memory.count == initial.device_memory.count);
    CHECK(app.load_texture(ASSET_DIR "gatehouse/orm.png").id);
    CHECK(app.stats().assets.images == 4);  // The same source sampled as sRGB.
    const auto merged = app.load_mesh(ASSET_DIR "gatehouse/gate.gltf");
    CHECK(merged.id && merged != gate[0].mesh);
    auto cube = app.load_model(ASSET_DIR "block.gltf");
    CHECK(cube.size() == 1 && cube.front().mesh == block);
    auto sun = app.load_model(ASSET_DIR "sun.gltf");
    CHECK(sun.size() == 1 && app.load_mesh(ASSET_DIR "sun.gltf") == sun.front().mesh);
    CHECK(app.render({}, copy));
    CHECK(app.release_assets());
    CHECK(sameResidency(empty, app.stats()));
    previous = {block, {ashlar}, {}};
    const Draw fresh{
        app.load_mesh(ASSET_DIR "sun.gltf"), {app.load_texture(ASSET_DIR "tile.png")}, {0, 0, -3}};
    CHECK(rejectsOldHandles(app, previous, fresh));
    CHECK(app.release_assets() && app.release_assets());
    CHECK(sameResidency(empty, app.stats()));
    CHECK(breakers(app));
    return true;
}

bool rootedAssets() {
    Engine app;
    CHECK(!app.open(480, 320, "Bad asset root", {}, ASSET_DIR "missing-dir"));
    CHECK(app.open(480, 320, "Rooted assets", {}, ASSET_DIR));
    const auto before = app.stats();
    CHECK(!app.load_mesh(ASSET_DIR "block.gltf").id);
    CHECK(!app.load_texture("../CMakeLists.txt").id);
    CHECK(sameResidency(before, app.stats()));
    const auto gate = app.load_model("gatehouse/gate.gltf");
    CHECK(gate.size() == 7);
    const auto current = app.stats();
    const auto alias   = app.load_model("gatehouse/./gate.gltf");
    CHECK(alias.size() == gate.size() && alias.front().mesh == gate.front().mesh);
    CHECK(app.load_texture("gatehouse/ashlar.png").id);
    CHECK(current.assets.images == app.stats().assets.images);
    CHECK(app.release_assets());
    CHECK(!app.render({}, gate));
    const auto next = app.load_model("gatehouse/gate.gltf");
    CHECK(next.size() == gate.size() && app.render({}, next));
    return true;
}

bool rollback(Draw foreign) {
    Engine app;
    CHECK(app.open(480, 320, "Asset rollback"));
    const auto empty = app.stats();
    Draw local{app.load_mesh(ASSET_DIR "block.gltf"),
               {app.load_texture(ASSET_DIR "gatehouse/ashlar.png")},
               {0, 0, -3}};
    CHECK(rejectsOldHandles(app, foreign, local));

    // The first primitive has no images. It creates a white binding in a
    // second descriptor pool before the next primitive exceeds the byte cap.
    namespace fs = std::filesystem;
    fixture::write(FIXTURE_DIR);
    for (int i = 0; i < 127; ++i) {
        const auto path = fs::path(FIXTURE_DIR) / (std::to_string(i) + ".png");
        fs::copy_file(ASSET_DIR "tile.png", path, fs::copy_options::update_existing);
        CHECK(app.load_texture(path.generic_string().c_str()).id);
    }
    const auto start = app.stats();
    CHECK(start.assets.texture_sets == 128);
    CHECK(app.set_texture_budget(start.textures.bytes));
    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK(app.load_model(FIXTURE_DIR "/late-texture.gltf").empty());
        CHECK(app.asset_error().find("primitive 1") != std::string::npos &&
              app.asset_error().find("texture budget") != std::string::npos);
        // The failed primitive fits the existing page. It must have
        // reserved a range and returned it during rollback.
        const auto after = app.stats();
        CHECK(after.meshes.reservations >= start.meshes.reservations + attempt + 1);
        CHECK(after.meshes.live == start.meshes.live && after.meshes.bytes == start.meshes.bytes &&
              after.meshes.pages == start.meshes.pages &&
              after.meshes.capacity == start.meshes.capacity);
        CHECK(after.device_memory.count == start.device_memory.count);
        CHECK(sameResidency(start, app.stats()));
    }
    CHECK(app.render({}, {&local, 1}));
    CHECK(app.set_texture_budget(UINT64_MAX));
    const auto recovered = app.load_model(FIXTURE_DIR "/late-texture.gltf");
    CHECK(recovered.size() == 3 && app.stats().assets.texture_sets == 130 &&
          app.render({}, recovered));
    const auto expanded = app.load_model(ASSET_DIR "gatehouse/gate.gltf");
    CHECK(expanded.size() == 7 && app.stats().assets.texture_sets > 128);
    CHECK(app.render({}, expanded));
    const auto full = app.stats();
    CHECK(app.load_model(ASSET_DIR "gatehouse/gate.gltf").size() == expanded.size());
    CHECK(sameResidency(full, app.stats()));
    CHECK(app.load_texture(ASSET_DIR "gatehouse/ashlar.png") == local.material.texture);
    CHECK(app.release_assets());
    CHECK(sameResidency(empty, app.stats()));
    const auto retry = app.load_model(ASSET_DIR "gatehouse/gate.gltf");
    CHECK(retry.size() == 7 && app.render({}, retry));
    return true;
}
}  // namespace

int main() {
#ifdef __OBJC__
    @autoreleasepool
#endif
    {
        Draw previous{};
        return reuse(previous) && rollback(previous) && rootedAssets() ? 0 : 1;
    }
}
