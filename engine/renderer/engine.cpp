#include "engine/engine.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

#include "assets/mesh.h"
#include "assets/panorama.h"
#include "engine/probe_rays.h"
#include "implementation.h"

namespace engine {
ProbeSequence::ProbeSequence(const Engine& app, bool requested)
    : enabled(requested && app.stats().ray_queries), app_(app) {}

void ProbeSequence::apply(Lighting& light, const ProbeGrid& grid) {
    if (!enabled) return;
    before_               = app_.stats().submitted;
    request.settings.grid = grid;
    update.reset_history  = request.settings.pass == 0;
    request.update        = &update;
    light.probe_rays      = &request;
}

bool ProbeSequence::submitted() {
    if (!enabled) return false;
    const auto id = app_.stats().submitted;
    if (id == before_) return false;
    before_ = id;
    ++request.settings.pass;
    return true;
}

Engine::Engine()  = default;
Engine::~Engine() = default;
bool Engine::open(int width, int height, const char* title, std::span<const EffectProgram> effects,
                  const char* asset_root, const char* environment, RendererOptions options) {
    if (impl || width <= 0 || height <= 0 || !title || !options.frames_in_flight ||
        options.frames_in_flight > gpu::maxFramesInFlight)
        return false;
    for (const auto& program : effects) {
        if (program.surface.empty() && program.resolve.empty()) return false;
        if (program.history && program.resolve.empty()) return false;
        if (program.packed && (program.surface.empty() || program.resolve.empty())) return false;
    }
    assets::Catalog catalog;
    if (asset_root) {
        try {
            catalog = assets::Catalog(asset_root);
        } catch (const std::invalid_argument&) {
            return false;
        }
    }
    assets::Panorama sky;
    if (environment) {
        const auto file = catalog.resolve(environment);
        std::string error;
        if (!file || !assets::load_panorama(file->filename, sky, error)) {
            std::cerr << (file ? error
                               : "Missing environment or path outside asset root: " +
                                     std::string(environment))
                      << "\n";
            return false;
        }
    }
    auto next    = std::make_unique<Impl>();
    next->window = platform::create_window(width, height, title);
    if (!next->window) return false;
    next->state = std::make_unique<VulkanState>(std::move(catalog));
    for (const auto& program : effects)
        next->state->pipelines.effects.push_back({program});
    const auto result =
        next->state->init(next->window, true, environment ? &sky : nullptr, options.validation,
                          options.frames_in_flight, options.indexed_textures, options.probe_rays);
    if (result != VK_SUCCESS) {
        std::cerr << "Renderer initialization failed (" << result << ")\n";
        return false;
    }
    impl = std::move(next);
    return true;
}
bool Engine::enable_profiling(profile::Detail detail) {
    return impl && impl->state->profiler.enable(impl->state->context.device, detail) == VK_SUCCESS;
}
profile::RendererStats Engine::stats() const {
    if (!impl) return {};
    const auto& state    = *impl->state;
    auto result          = state.stats;
    result.width         = state.target.extent.width;
    result.height        = state.target.extent.height;
    result.device_memory = state.resources.allocations;
    result.meshes        = state.resources.meshMemory;
    result.assets        = state.resources.resident();
    result.assets.meshes -= state.resources.vacant.size();
    result.textures = state.resources.textureMemory;
    result.uploads  = state.resources.uploads;
    return result;
}
graph::Inspection Engine::inspect_graph() const {
    return impl ? impl->state->graph.inspect() : graph::Inspection{};
}
void Engine::reset_history() {
    if (impl) impl->state->graph.invalidate();
}
bool Engine::drain_profiles(std::vector<profile::Frame>& completed) {
    completed.clear();
    return impl && impl->state->drainProfiles(completed) == VK_SUCCESS;
}
bool Engine::set_texture_budget(uint64_t bytes) {
    if (!impl || bytes < impl->state->resources.textureMemory.bytes) return false;
    impl->state->resources.textureMemory.budget = bytes;
    return true;
}
bool Engine::poll(Input& input) {
    if (!impl) return false;
    impl->state->profiler.poll();
    platform::poll_events(impl->window, &input);
    return !platform::should_close(impl->window);
}
void Engine::cancel_close() {
    if (impl) platform::cancel_close(impl->window);
}
void Engine::minimum_size(int width, int height) {
    if (impl) platform::minimum_size(impl->window, width, height);
}
Mesh Engine::load_mesh(const char* path) {
    return impl ? impl->state->assets.loadMesh(path) : Mesh{};
}
bool Engine::set_mesh(Mesh& handle, std::span<const SurfaceVertex> vertices,
                      std::span<const uint32_t> indices) {
    if (!impl || vertices.empty() || indices.empty() || indices.size() % 3 ||
        vertices.size() > UINT32_MAX || indices.size() > UINT32_MAX)
        return false;
    for (auto i : indices)
        if (i >= vertices.size()) return false;
    assets::Geometry geometry;
    geometry.vertices.reserve(vertices.size());
    for (const auto& [p, n, u, v] : vertices) {
        if (!is_finite(p) || !is_finite(n) || !std::isfinite(u) || !std::isfinite(v) ||
            dot(n, n) < 1e-10f)
            return false;
        geometry.vertices.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}, {u, v}, {}});
    }
    geometry.indices.assign(indices.begin(), indices.end());
    return impl->state->assets.setMesh(handle, geometry);
}
bool Engine::release_mesh(Mesh& handle) {
    return impl && impl->state->assets.releaseMesh(handle);
}
Texture Engine::load_texture(const char* path) {
    return impl ? impl->state->assets.loadTexture(path) : Texture{};
}
Texture Engine::white_texture() {
    return impl ? impl->state->assets.whiteTexture() : Texture{};
}
std::vector<Draw> Engine::upload_scene(const StaticScene& scene) {
    if (!impl) return {};
    return impl->state->assets.uploadScene(scene);
}
std::vector<Draw> Engine::load_model(const char* path, ModelInfo* info) {
    if (info) *info = {};
    if (!impl) return {};
    return impl->state->assets.loadModel(path, info);
}
std::string Engine::asset_error() const {
    return impl ? impl->state->assets.error() : "Open the engine before loading assets";
}
bool Engine::release_assets() {
    return impl && impl->state->releaseAssets();
}
bool Engine::reload_surface(const std::string& path) {
    if (!impl) return false;
    auto& state       = *impl->state;
    const auto result = state.pipelines.reloadSurface(state.context.device, path);
    if (result != VK_SUCCESS) {
        std::cerr << "Cannot replace surface shader " << path << " (" << result << ")\n";
        return false;
    }
    state.graph.invalidate();
    state.stats.pipelines_created += 2;
    return true;
}
bool Engine::render(const Camera& camera, std::span<const Draw> objects, PointLight light,
                    Lighting lighting, const char* capture, const InstanceScene& instances,
                    HdrImage* hdr, TemporalImage* temporal) {
    if (!impl) return false;
    if (lighting.probe_rays && !impl->state->stats.ray_queries) return false;
    if (lighting.lighting_view > LightingView::reflected_sky ||
        (lighting.probes &&
         lighting.probes->data().size_bytes() > impl->state->resources.maxStorageBytes))
        return false;
    const auto limit = impl->state->resources.maxLights;
    const bool taa   = lighting.antialiasing && lighting.temporal_aa;
    if (!(lighting.render_scale >= .5f && lighting.render_scale <= 1.f) ||
        lighting.temporal_view < TemporalView::color ||
        lighting.temporal_view > TemporalView::reference ||
        (lighting.temporal_view == TemporalView::reference && lighting.render_scale != 1.f) ||
        (!taa && (temporal || lighting.temporal_view != TemporalView::color)))
        return false;
    if (lighting.geometry >= GeometryMode::hiz && lighting.light_mode == LightMode::single_pass)
        return false;
    if (lighting.geometry >= GeometryMode::gpu && !impl->state->stats.gpu_geometry) return false;
    if (lighting.geometry < GeometryMode::automatic || lighting.geometry > GeometryMode::predict ||
        lighting.light_mode < LightMode::automatic ||
        lighting.light_mode > LightMode::single_pass || lighting.points.size() > limit ||
        lighting.spots.size() > limit - lighting.points.size())
        return false;
    auto finite = [](Vec3 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    const auto& local = lighting.local_shadows;
    if (local.filter < LocalShadowFilter::off || local.filter > LocalShadowFilter::soft ||
        (local.tile_size != 128 && local.tile_size != 256 && local.tile_size != 512) ||
        local.max_updates < 1 || local.max_updates > 4 || local.samples < 4 || local.samples > 64 ||
        !(local.near_plane > 0 && std::isfinite(local.near_plane)) ||
        !(local.bias >= 0 && std::isfinite(local.bias)))
        return false;
    auto validLight = [&](const auto& p) {
        return finite(p.position) && finite(p.intensity) && std::isfinite(p.range) &&
               p.range >= 0 && std::isfinite(p.radius) && p.radius >= 0 &&
               std::isfinite(p.source_radius) && p.source_radius >= 0;
    };
    const bool live  = lighting.probe_rays && lighting.probe_rays->update;
    auto nonnegative = [&](Vec3 v) { return finite(v) && v.x >= 0 && v.y >= 0 && v.z >= 0; };
    if (live && (lighting.probes || !nonnegative(lighting.sun_radiance) ||
                 !std::isfinite(dot(lighting.sun_direction, lighting.sun_direction)) ||
                 !std::isfinite(lighting.environment) || lighting.environment < 0 ||
                 !nonnegative(light.intensity)))
        return false;
    if (!validLight(light)) return false;
    for (const auto& p : lighting.points)
        if (!validLight(p) || (live && !nonnegative(p.intensity))) return false;
    for (const auto& p : lighting.spots) {
        const auto length2 = dot(p.direction, p.direction);
        if (!validLight(p) || (live && !nonnegative(p.intensity)) ||
            !(length2 > 0 && std::isfinite(length2)) ||
            !(p.inner_angle >= 0 && p.inner_angle < p.outer_angle && p.outer_angle <= 1.57079633f))
            return false;
    }
    const auto center = lighting.shadow_center;
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
        !std::isfinite(lighting.shadow_extent) ||
        dot(lighting.sun_direction, lighting.sun_direction) < 1e-8f || lighting.exposure < 0 ||
        !(lighting.shadow_extent > 0) || !(camera.nearest > 0) ||
        !(camera.farthest > camera.nearest) || !(camera.focal_length > 0) ||
        !std::isfinite(camera.focal_length) || !std::isfinite(camera.farthest) ||
        !finite(camera.position) || !std::isfinite(camera.yaw) || !std::isfinite(camera.pitch))
        return false;
    const auto& effects = impl->state->pipelines.effects;
    if (lighting.effect.slot >= effects.size()) return false;
    const bool packed = effects[lighting.effect.slot].program.packed;
    auto valid        = [&](const Draw& item) {
        // A packed frame and its resolve must agree on the meaning of every pixel.
        if (const auto selected = item.material.effect) {
            if (packed || selected->slot >= effects.size() ||
                effects[selected->slot].program.packed)
                return false;
        }
        if (!item.material.alpha.valid() ||
            !impl->state->assets.owns(item.mesh, item.material.texture) || !item.scale.x ||
            !item.scale.y || !item.scale.z)
            return false;
        const auto previous = item.motion.previous_positions;
        return previous.empty() ||
               (previous.size() == impl->state->resources.mesh(item.mesh).vertexCount &&
                std::ranges::all_of(previous, finite));
    };
    for (const auto& item : objects)
        if (!valid(item) ||
            (item.lod && (!(item.lod->distance >= 0) || !std::isfinite(item.lod->distance) ||
                          !impl->state->assets.owns(item.lod->mesh, item.material.texture))))
            return false;
    if (!instances.instances.empty()) {
        // Bound all indexing before touching GPU memory or acquiring a swapchain image.
        if (instances.instances.size() > 65535u * 64 || instances.models.size() > 65535 ||
            instances.occluders.size() > 65535 || instances.poses.size() > (1u << 21) ||
            (instances.joints == 0) != instances.poses.empty() ||
            (instances.joints && instances.poses.size() % instances.joints))
            return false;
        for (const auto& model : instances.models) {
            if (!(model.radius > 0) || !(model.lod_distance >= 0)) return false;
            for (const Draw* item : {&model.near_mesh, &model.far_mesh}) {
                if (item->lod || !valid(*item)) return false;
                if (instances.joints &&
                    impl->state->resources.mesh(item->mesh).maxJoint >= instances.joints)
                    return false;
            }
        }
        const size_t poses = instances.joints ? instances.poses.size() / instances.joints : 1;
        for (const auto& inst : instances.instances)
            if (inst.model >= instances.models.size() || inst.pose >= poses || !(inst.scale > 0))
                return false;
    }
    const auto result =
        impl->state->drawFrame(camera, objects, light, lighting, capture, instances, hdr, temporal);
    if (result != VK_SUCCESS) std::cerr << "Draw failed (" << result << ")\n";
    return result == VK_SUCCESS;
}

}  // namespace engine
