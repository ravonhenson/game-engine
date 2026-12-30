#include <array>
#include <iostream>

#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

int test() {
    using namespace engine;
    Engine app;
    // Check successive draw modes against the directly preceding submission.
    CHECK(app.open(320, 200, "Instance validation", {}, nullptr, nullptr, {.frames_in_flight = 1}));
    CHECK(app.enable_profiling(profile::Detail::shadows));
    const auto mesh  = app.load_mesh(ASSET_DIR "battlefield/footman.gltf");
    const auto proxy = app.load_mesh(ASSET_DIR "battlefield/footman_far.gltf");
    const std::array textures{app.load_texture(ASSET_DIR "battlefield/lagoon.png"),
                              app.load_texture(ASSET_DIR "battlefield/coral.png")};
    CHECK(mesh.id && proxy.id && textures[0].id && textures[1].id);
    std::array<InstanceModel, 2> models;
    for (unsigned i = 0; i < models.size(); ++i)
        models[i] = {{mesh, {textures[i]}, {}}, {proxy, {textures[i]}, {}}, 1, 1.28f, 9};
    std::array<Instance, 6> units{{{{-1, 0, 6}},
                                   {{0, 0, -5}},
                                   {{2, 0, 5}, 0, 1},
                                   {{100, 0, 6}},
                                   {{0, 0, 16}},
                                   {{.5f, 0, 6}}}};
    const Camera eye{{0, 2, 10}};
    const std::array<Occluder, 1> walls{{{-3, 0, 3, 4, 0}}};
    std::vector<Mat4> poses(10, model_matrix({}, {1, 1, 1}, 0));
    InstanceScene scene{models, units, poses, 10, Submission::Instanced, walls};
    Lighting light;
    light.antialiasing = false; // Count just the scene, shadows and resolve.
    auto render = [&](const char* path = nullptr) {
        return app.render(eye, {}, {}, light, path, scene);
    };
    units[0].pose = 1;
    CHECK(!render());
    units[0].pose  = 0;
    units[0].model = 2;
    CHECK(!render());
    units[0].model = 0;
    scene.joints   = 5;
    CHECK(!render());
    scene.joints = 10;
    CHECK(app.stats().submitted == 0);

    auto checkPrevious = [&](unsigned visible, unsigned near, unsigned draws) {
        auto stats = app.stats().frame.previous_instances;
        return stats && stats->supplied == 6 && stats->visible == visible &&
               stats->detailed == near && stats->draws == draws && stats->buffer_bytes > 0;
    };
    const char* path = "instance-frame.png";
    platform::Pixels reference, current;
    CHECK(render(path));
    CHECK(!app.stats().frame.previous_instances);
    CHECK(platform::load_image(path, reference));
    unsigned prev = 6;  // Three main batches, two shadow batches and the resolve.
    for (auto mode : {Submission::Individual, Submission::Indirect, Submission::GpuCull}) {
        scene.submission = mode;
        CHECK(render(path));
        CHECK(checkPrevious(4, 3, prev));
        CHECK(platform::load_image(path, current));
        CHECK(current.rgba == reference.rgba);
        prev = mode == Submission::Individual ? 11 : mode == Submission::GpuCull ? 7 : 6;
    }
    poses[1][12] = .23f;
    CHECK(render(path));
    CHECK(checkPrevious(4, 3, prev));
    CHECK(platform::load_image(path, current));
    CHECK(current.rgba != reference.rgba);
    light.cascaded_shadows = true;
    CHECK(render(path));
    CHECK(checkPrevious(4, 3, 7));
    CHECK(platform::load_image(path, reference));
    scene.submission = Submission::Individual;
    CHECK(render(path));
    CHECK(checkPrevious(4, 3, 11)); // Four GPU main batches, six shadow batches, resolve.
    const auto batched = app.stats().frame.previous_shadows;
    CHECK(batched && batched->count == 3);
    for (const auto& tile : batched->cascades)
        CHECK(tile.draws == 2 && tile.triangles > 0);
    CHECK(platform::load_image(path, current));
    CHECK(current.rgba == reference.rgba);
    light.shadows    = false;
    scene.submission = Submission::GpuOcclusion;
    CHECK(render());
    CHECK(checkPrevious(4, 3, 23)); // Four visible, six casters per split and resolve.
    const auto individual = app.stats().frame.previous_shadows;
    CHECK(individual && individual->count == 3);
    for (const auto& tile : individual->cascades)
        CHECK(tile.draws == 6 && tile.triangles == batched->cascades[0].triangles);
    CHECK(walls[0].hides(eye.position, {0, 1, -5}, 1.28f));
    for (auto& unit : units)
        unit.position.z = 20;
    CHECK(render());
    CHECK(checkPrevious(3, 3, 5));
    const auto disabled = app.stats().frame.previous_shadows;
    CHECK(disabled && !disabled->count && !disabled->gpu_ms);
    scene.submission = Submission::Instanced;
    CHECK(render());
    CHECK(checkPrevious(0, 0, 5));
    CHECK(app.render(eye, {}));
    CHECK(checkPrevious(0, 0, 1));
    // Cross a workgroup and grow the streams after a frame without any instances.
    std::vector<Instance> crowd(131, Instance{{0, 0, 6}});
    scene.instances  = crowd;
    scene.submission = Submission::GpuCull;
    scene.joints     = 0;
    scene.poses      = {};
    CHECK(render());
    CHECK(!app.stats().frame.previous_instances);
    const auto allocations = app.stats().device_memory.count;
    CHECK(render());
    const auto stats = app.stats();
    CHECK(stats.device_memory.count == allocations);
    CHECK(stats.frame.previous_instances && stats.frame.previous_instances->visible == 131);
    CHECK(app.release_assets());
    CHECK(!render());
    return 0;
}

int main() {
#ifdef __OBJC__
    @autoreleasepool
#endif
    {
        return test();
    }
}
