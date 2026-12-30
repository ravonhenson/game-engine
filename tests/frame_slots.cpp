// Change the scene while earlier draws are outstanding. Capture only every third
// frame so both slots render the reference views with intervening async work.
#include <array>
#include <iostream>
#include <utility>
#include <vector>

#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__)) {                                                                      \
            std::cerr << "Frame scheduling failed at " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {
using namespace engine;
using Views = std::array<platform::Pixels, 4>;

int sequence(uint32_t count, Views& reference) {
    Engine app;
    CHECK(
        app.open(320, 200, "Frame scheduling", {}, nullptr, nullptr, {.frames_in_flight = count}));
    CHECK(app.stats().frames_in_flight == count);
    std::vector<profile::Frame> tail;
    CHECK(!app.drain_profiles(tail));
    CHECK(app.enable_profiling(profile::Detail::shadows));
    const auto initial = app.stats();
    const auto soldier = app.load_mesh(ASSET_DIR "battlefield/footman.gltf");
    const auto paint   = app.load_texture(ASSET_DIR "battlefield/lagoon.png");
    const auto white   = app.white_texture();
    CHECK(soldier.id && paint.id && white.id);
    const Draw actor{soldier, {paint}, {}};
    const InstanceModel model{actor, actor, 1, 1.28f, 20};
    std::array<Instance, 3> units{};
    units[1].position.x = -.9f;
    units[2].position.x = .9f;
    std::vector<Mat4> bones(10, model_matrix({}, {1, 1, 1}, 0));
    constexpr std::array<uint32_t, 3> passes{0, 1, 3};
    uint64_t completed = 0;
    auto matches       = [&](const profile::Frame& frame) {
        if (frame.completed_submission != ++completed) return false;
        const auto mode = (completed - 1) % 3;
        return frame.previous_instances && frame.previous_instances->supplied == mode + 1 &&
               frame.previous_instances->visible == mode + 1 && frame.previous_shadows &&
               frame.previous_shadows->count == passes[mode] &&
               bool(frame.previous_gpu_ms) == bool(initial.timestamp_bits);
    };
    Input input;
    Mesh mesh;
    for (uint32_t i = 0; i < 14; ++i) {
        CHECK(app.poll(input));
        const auto mode    = i % 3;
        const auto view    = i / 3;
        const bool capture = mode == 2;
        // Between successive captures vary only the joint pose, camera, then mesh.
        bones[1][12] = capture ? (view ? .28f : 0.f) : -.2f * (mode + 1);
        const Camera eye{{capture ? (view >= 2 ? .35f : 0.f) : -.35f, 1, 5}};
        Lighting light;
        light.shadows          = mode != 0;
        light.cascaded_shadows = mode == 2;
        light.antialiasing     = mode != 1;
        const InstanceScene scene{
            {&model, 1}, {units.data(), size_t(mode + 1)}, bones, 10, Submission::GpuCull};
        const float top              = capture ? (view >= 3 ? .1f : 1.1f) : .2f * mode;
        const SurfaceVertex tri[]    = {{{-2.5f, -.5f, 0}, {0, 0, 1}},
                                        {{-1.2f, -.5f, 0}, {0, 0, 1}},
                                        {{-2, top, 0}, {0, 0, 1}}};
        constexpr uint32_t indices[] = {0, 1, 2};
        const auto old               = mesh.id;
        if (i && i % 2 == 0) CHECK(app.release_mesh(mesh) && !mesh.id);
        CHECK(app.set_mesh(mesh, tri, indices) && (!old || old == mesh.id));
        const Draw flag{mesh, {white, {1, .1f, 0}}, {0, 1, 0}};
        constexpr auto path = "frame-slot.png";
        CHECK(app.render(eye, {&flag, 1}, {}, light, capture ? path : nullptr, scene));
        const auto stats = app.stats();
        CHECK(stats.submitted == i + 1 && stats.frame.poll_to_present_ms);
        CHECK(stats.frame.outstanding_at_prepare < count);
        CHECK(stats.uploads.batches == i + 1 && stats.uploads.meshes == i + 2);
        CHECK(stats.pipelines_created == initial.pipelines_created);
        if (i < count) {
            CHECK(!stats.frame.completed_submission && !stats.frame.previous_gpu_ms &&
                  !stats.frame.previous_instances && !stats.frame.previous_shadows);
        } else {
            CHECK(matches(stats.frame));
        }
        if (capture) {
            platform::Pixels image;
            CHECK(view < reference.size() && platform::load_image(path, image));
            if (count == 1) {
                if (view) CHECK(reference[view - 1].rgba != image.rgba);
                reference[view] = std::move(image);
            } else {
                CHECK(reference[view].rgba == image.rgba);
            }
        }
    }
    // Reset with outstanding work, then drain the last two measurements exactly once.
    CHECK(app.release_assets());
    CHECK(app.drain_profiles(tail) && tail.size() == count);
    for (const auto& frame : tail)
        CHECK(matches(frame));
    CHECK(completed == 14 && app.stats().submitted == 14);
    CHECK(app.drain_profiles(tail) && tail.empty());
    CHECK(app.render({}, {}));
    CHECK(!app.stats().frame.completed_submission && !app.stats().frame.poll_to_present_ms);
    CHECK(app.drain_profiles(tail) && tail.size() == 1);
    CHECK(tail[0].completed_submission == 15 && !tail[0].previous_instances);
    return 0;
}
}  // namespace

int main() {
    engine::Engine invalid;
    for (uint32_t count : {0u, 3u})
        CHECK(!invalid.open(320, 200, "Invalid slot count", {}, nullptr, nullptr,
                            {.frames_in_flight = count}));
    Views reference;
    CHECK(!sequence(1, reference));
    return sequence(2, reference);
}
