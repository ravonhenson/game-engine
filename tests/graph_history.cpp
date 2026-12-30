#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "engine/engine.h"
#include "vulkan/state.h"

#define CHECK(...)                                                                              \
    do {                                                                                        \
        if (!(__VA_ARGS__)) {                                                                   \
            std::cerr << "History check failed at " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                           \
        }                                                                                       \
    } while (false)

namespace {
using namespace engine;
const EffectProgram temporal{.resolve = HISTORY_SHADER, .history = true};
constexpr auto path = "graph-history.png";

bool marker(const platform::Pixels& pixels) {
    if (pixels.rgba.empty()) return false;
    for (size_t i = 0; i < pixels.rgba.size(); i += 4)
        if (pixels.rgba[i] != 255 || pixels.rgba[i + 1] != 0 || pixels.rgba[i + 2] != 255)
            return false;
    return true;
}

int animation(uint32_t slots) {
    Engine app;
    const EffectProgram invalid{.surface = HISTORY_SHADER, .history = true};
    CHECK(!app.open(320, 200, "History needs a resolve", {&invalid, 1}));
    const std::array programs{temporal, EffectProgram{.resolve = HISTORY_SHADER}, temporal};
    CHECK(app.open(320, 200, "Graph history", programs, nullptr, nullptr,
                   {.frames_in_flight = slots}));
    CHECK(app.enable_profiling(profile::Detail::graph));
    CHECK(!app.inspect_graph().submission);
    const auto mesh  = app.load_mesh(ASSET_DIR "battlefield/footman.gltf");
    const auto paint = app.load_texture(ASSET_DIR "battlefield/lagoon.png");
    CHECK(mesh.id && paint.id);
    const Draw actor{mesh, {paint}, {}};
    const InstanceModel model{actor, actor, 1, 1.28f, 20};
    Instance soldier{};
    std::vector<Mat4> bones(10, model_matrix({}, {1, 1, 1}, 0));
    const InstanceScene instances{{&model, 1}, {&soldier, 1}, bones, 10, Submission::GpuCull};
    const Camera camera{{0, 1, 5}};
    Lighting lighting;
    lighting.shadows      = false;
    lighting.antialiasing = false;
    Input input;
    std::vector<std::vector<std::string>> schedules;
    uint64_t completed = 0;
    auto measured      = [&](const profile::Frame& f) {
        if (f.completed_submission != ++completed || completed > schedules.size()) return false;
        const auto& names = schedules[completed - 1];
        if (f.previous_passes.size() != names.size() || f.previous_shadows) return false;
        if (bool(f.previous_before_graph_ms) != bool(f.previous_gpu_ms)) return false;
        if (bool(f.previous_upload_bytes) != (completed == 1)) return false;
        if (bool(f.previous_upload_gpu_ms) != (completed == 1 && f.previous_gpu_ms)) return false;
        double sum = f.previous_upload_gpu_ms.value_or(0) + f.previous_before_graph_ms.value_or(0);
        for (size_t i = 0; i < names.size(); ++i) {
            const auto& p = f.previous_passes[i];
            if (p.name != names[i] || p.record_ms < 0 || bool(p.gpu_ms) != bool(f.previous_gpu_ms))
                return false;
            sum += p.gpu_ms.value_or(0);
        }
        return std::abs(sum - f.previous_gpu_ms.value_or(0)) < .000001;
    };
    platform::Pixels pixels;
    HdrImage hdr;
    graph::Inspection info;
    auto draw = [&](unsigned pose, bool capture, bool current, uint64_t previous) -> int {
        CHECK(app.poll(input));
        soldier.position.x        = -.9f + .6f * (pose % 4);
        bones[1][12]              = -.22f + .15f * (pose % 4);
        lighting.parameters[0][0] = current ? 1.f : 0.f;
        CHECK(app.render(camera, {}, {}, lighting, capture ? path : nullptr, instances,
                         capture ? &hdr : nullptr));
        info = app.inspect_graph();
        CHECK(info.frame_slot == schedules.size() % slots);
        CHECK(info.submission == schedules.size() + 1 && info.previous_history == previous);
        CHECK(info.plan && info.plan.removed == std::vector<std::string>{"Shadows"});
        CHECK(info.plan.steps.front().name == "Instance cull" &&
              info.plan.steps.back().name == "Present");
        CHECK(info.allocation_bytes.size() == info.plan.resources.size());
        CHECK(info.peak_bytes >= info.pooled_bytes + info.history_bytes);
        CHECK(info.pooled_bytes >= info.active_transient_bytes && info.active_transient_bytes);
        size_t historyReads = 0;
        for (size_t i = 0; i < info.plan.resources.size(); ++i) {
            const auto& res = info.plan.resources[i];
            if (res.name == "Previous HDR") {
                CHECK(res.lifetime == graph::Lifetime::history && info.allocation_bytes[i]);
                ++historyReads;
            }
            if (res.name == "Shadow atlas")
                CHECK(!info.allocation_bytes[i] && res.first == graph::unused);
        }
        CHECK(historyReads == (previous ? 1 : 0));
        schedules.emplace_back();
        for (const auto& s : info.plan.steps)
            schedules.back().push_back(s.name);
        const auto stats = app.stats();
        if (stats.frame.completed_submission)
            CHECK(measured(stats.frame));
        else
            CHECK(stats.frame.previous_passes.empty());
        if (capture) {
            CHECK(platform::load_image(path, pixels));
            CHECK(hdr.width == pixels.width && hdr.height == pixels.height &&
                  hdr.rgba.size() == hdr.width * hdr.height * 4 &&
                  std::ranges::any_of(hdr.rgba, [](float x) { return x > 0; }));
        }
        return 0;
    };

    // Capture the current image independently, with history disabled, at four poses.
    lighting.effect = {2};
    // Expanding this slot's query range for capture must leave the other slot's results intact.
    CHECK(!draw(0, false, true, 0));
    std::array<platform::Pixels, 4> reference;
    for (unsigned i = 0; i < reference.size(); ++i) {
        CHECK(!draw(i, true, true, 0));
        CHECK(!info.history_bytes && info.plan.transients.size() == 2 && !marker(pixels));
        for (unsigned j = 0; j < i; ++j)
            CHECK(reference[j].rgba != pixels.rgba);
        reference[i] = pixels;
    }
    CHECK(info.pooled_bytes == slots * info.active_transient_bytes &&
          info.pooled_images == 2 * slots);
    lighting.effect     = {1};
    lighting.light_mode = LightMode::clustered;
    uint64_t firstHistoryBytes{};
    for (unsigned i = 0; i < 14; ++i) {
        // Leave intervening frames asynchronous. Every sampled pose differs
        // from both the current frame and the last use of this frame slot.
        const bool capture = !i || i % 3 == 2;
        CHECK(!draw(i, capture, false, i ? info.submission : 0));
        CHECK(info.plan.transients.size() == 1);
        if (!i) {
            CHECK(marker(pixels) && info.history_bytes);
            firstHistoryBytes = info.history_bytes;
        } else {
            CHECK(info.history_bytes == 2 * firstHistoryBytes && info.history_images == 2);
            if (capture) CHECK(pixels.rgba == reference[(i - 1) % 4].rgba);
        }
    }
    const auto warm = app.stats().device_memory.count;
    for (unsigned i = 0; i < 8; ++i)
        CHECK(!draw(i, false, false, info.submission));
    CHECK(warm == app.stats().device_memory.count);

    // A rejected input, an explicit camera cut, an effect change and a gap.
    CHECK(!app.render(camera, {}, {}, {.effect = {999}}));
    CHECK(!draw(1, true, false, info.submission) && pixels.rgba == reference[3].rgba);
    app.reset_history();
    CHECK(!draw(2, true, false, 0) && marker(pixels));
    CHECK(!draw(3, true, false, info.submission) && pixels.rgba == reference[2].rgba);
    lighting.effect = {3};
    CHECK(!draw(2, true, false, 0) && marker(pixels));
    lighting.effect = {2};
    CHECK(!draw(0, false, true, 0));
    lighting.effect = {3};
    CHECK(!draw(1, true, false, 0) && marker(pixels));
    CHECK(app.reload_surface({}));
    CHECK(!draw(0, true, false, 0) && marker(pixels));
    const auto highWater = info.pooled_bytes + info.history_bytes;
    CHECK(highWater == info.peak_bytes);
    CHECK(app.release_assets());
    const auto released = app.inspect_graph();
    CHECK(!released.history_bytes && !released.pooled_bytes && released.peak_bytes == highWater);
    std::vector<profile::Frame> tail;
    CHECK(app.drain_profiles(tail) && tail.size() == slots);
    for (const auto& f : tail)
        CHECK(measured(f));
    CHECK(completed == schedules.size());
    CHECK(app.render(camera, {}, {}, lighting, path) && platform::load_image(path, pixels) &&
          marker(pixels));
    CHECK(app.inspect_graph().peak_bytes == highWater);
    return 0;
}

VKAPI_ATTR VkResult VKAPI_CALL reject(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

int recovery() {
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Graph recovery"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    state.pipelines.effects.push_back({temporal});
    CHECK(state.init(window.get(), true) == VK_SUCCESS);
    const auto draws = state.assets.loadModel(ASSET_DIR "battlefield/footman.gltf");
    CHECK(draws.size() == 1);
    Lighting lighting;
    lighting.effect       = {1};
    lighting.antialiasing = lighting.shadows = false;
    const Camera camera{{0, 1, 5}};
    auto frame                = [&] { return state.drawFrame(camera, draws, {}, lighting, path); };
    lighting.parameters[0][0] = 1.f;
    CHECK(frame() == VK_SUCCESS);
    platform::Pixels reference, pixels;
    CHECK(platform::load_image(path, reference) && !marker(reference));
    lighting.parameters[0][0] = 0.f;
    const auto realSubmit     = state.context.submit;
    state.context.submit      = reject;
    CHECK(state.drawFrame(camera, {}, {}, lighting) == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(state.graph.inspect().submission == 1 && state.stats.submitted == 1);
    state.context.submit = realSubmit;
    CHECK(state.drawFrame(camera, {}, {}, lighting, path) == VK_SUCCESS);
    CHECK(state.graph.inspect().previous_history == 1);
    CHECK(platform::load_image(path, pixels) && pixels.rgba == reference.rgba);
    CHECK(frame() == VK_SUCCESS && platform::load_image(path, pixels));
    CHECK(pixels.rgba != reference.rgba && !marker(pixels));
#ifdef _WIN32
    const auto hwnd = GetActiveWindow();
    CHECK(hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
    ShowWindow(hwnd, SW_MINIMIZE);
    platform::poll_events(window.get());
    CHECK(state.drawFrame(camera, {}, {}, lighting) == VK_SUCCESS &&
          state.graph.inspect().submission == 3);
    ShowWindow(hwnd, SW_RESTORE);
    platform::poll_events(window.get());
    CHECK(frame() == VK_SUCCESS && state.graph.inspect().previous_history == 3);
    CHECK(platform::load_image(path, pixels) && pixels.rgba == reference.rgba);
    CHECK(SetWindowPos(hwnd, nullptr, 0, 0, 520, 360, SWP_NOMOVE | SWP_NOZORDER));
    platform::poll_events(window.get());
    CHECK(frame() == VK_SUCCESS && platform::load_image(path, pixels));
    CHECK(!state.graph.inspect().previous_history && marker(pixels) &&
          pixels.width != reference.width);
    CHECK(frame() == VK_SUCCESS && platform::load_image(path, pixels) && !marker(pixels));
#endif
    return 0;
}
}  // namespace

int main() {
    for (auto slots : {1u, 2u})
        if (animation(slots)) return 1;
    return recovery();
}
