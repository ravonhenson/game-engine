#pragma once

#include <bit>
#include <chrono>
#include <sstream>
#include <unordered_map>

#include "engine/affine.h"
#include "path_compare.h"
#include "path_output.h"

namespace reference::rays {
using namespace engine;
using Hits = std::vector<ProbeRayHit>;

inline std::ofstream file(const fs::path& path) {
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(path, std::ios::binary);
    stream << std::setprecision(10);
    return stream;
}

struct Capture : ProbeRayCapture {
    double worldMax{}, worldSum{};
    size_t decodedAlpha{};
    profile::ProbeRayStats stats;
};

// Isolate the hardware BC3 decoder from the opacity decision. Expand each
// distinct base map once, with the same decoder used by the CPU tracer.
inline size_t decodeAlpha(StaticScene& scene) {
    using Image = std::shared_ptr<const assets::PreparedImage>;
    std::unordered_map<Image, Image> decoded;
    for (const auto& draw : scene.draws) {
        const auto& mat = draw.material;
        if (mat.alpha.mode == AlphaMode::opaque || !mat.texture.id) continue;
        auto& base = scene.textures.at(mat.texture.id - 1)[0];
        if (!base || base->texture.encoding != assets::Encoding::bc3) continue;
        auto [entry, add] = decoded.try_emplace(base);
        if (add)
            entry->second = std::make_shared<assets::PreparedImage>(
                assets::PreparedImage{base->index, assets::decompress(base->texture)});
        base = entry->second;
    }
    return decoded.size();
}

// Time the command actually submitted. Read back just the first dispatch.
// Later frames use fresh rotations without uploading new geometry or reading results.
inline Capture capture(Engine& app, std::span<const Draw> draws, const Camera& camera,
                       Lighting light, ProbeRaySettings settings, uint32_t frames,
                       const fs::path& root) {
    Capture result;
    ProbeRayRequest request{settings, &result};
    light.probe_rays   = &request;
    light.light_mode   = LightMode::clustered;
    light.antialiasing = light.temporal_aa = false;
    const bool timing                      = app.enable_profiling(profile::Detail::graph);
    if (frames && !timing) throw std::runtime_error("GPU graph timestamps unavailable");
    auto out = file(root / "ray-timing.csv");
    out << "phase,submission,rotation,build_ms,trace_ms,copy_ms,frame_ms,upload_bytes\n";
    uint64_t saved      = 0;
    const uint64_t warm = frames ? 24 : 0;
    auto collect        = [&](const profile::Frame& frame) {
        const auto id = frame.completed_submission;
        if (!id) return;
        if (id != ++saved || !frame.previous_gpu_ms) throw std::runtime_error("Missing ray timing");
        auto duration = [&](const char* label, bool required) {
            const auto entry =
                std::ranges::find(frame.previous_passes, label, &profile::PassTiming::name);
            if (entry == frame.previous_passes.end() && !required) return 0.;
            if (entry == frame.previous_passes.end() || !entry->gpu_ms)
                throw std::runtime_error("Missing GPU pass time: " + std::string(label));
            return *entry->gpu_ms;
        };
        const bool steady  = id > warm + 1;
        const double build = duration("Build probe hierarchy", id <= 2);
        const double trace = duration("Trace probe rays", true);
        const double copy  = duration("Read probe hits", id == 1);
        if (steady && (build || copy || frame.previous_upload_bytes))
            throw std::runtime_error("Unexpected build, upload or readback during steady tracing");
        if (id == 1)
            std::cout << "GPU build " << build << " ms   trace " << trace << " ms   readback "
                      << copy << " ms\n";
        out << (id == 1  ? "first"
                       : steady ? "steady"
                                : "warmup")
            << ',' << id << ',' << settings.pass + uint32_t(id - 1) << ',' << build << ',' << trace
            << ',' << copy << ',' << *frame.previous_gpu_ms << ',' << frame.previous_upload_bytes
            << '\n';
    };
    Input input;
    for (uint64_t n = 0; n < 1 + warm + frames; ++n) {
        request.settings.pass = settings.pass + uint32_t(n);
        request.readback      = n == 0 ? &result : nullptr;
        if (!app.poll(input) || !app.render(camera, draws, {}, light))
            throw std::runtime_error("Probe ray dispatch failed");
        const auto stats = app.stats();
        if (stats.submitted != n + 1 || stats.probe_rays.probes != settings.grid.size() ||
            stats.probe_rays.readback != (n == 0))
            throw std::runtime_error("Incomplete probe dispatch");
        if (n == 0) result.stats = stats.probe_rays;
        if (n > 0 && (stats.probe_rays.built_meshes || (n >= 2 && stats.probe_rays.built_top)))
            throw std::runtime_error("Static scene hierarchy was rebuilt");
        if (n >= 2 &&
            (stats.probe_rays.surface_bytes_written || stats.probe_rays.descriptors_updated))
            throw std::runtime_error("Static probe surface data was resubmitted");
        if (timing) collect(stats.frame);
    }
    if (timing) {
        std::vector<profile::Frame> pending;
        if (!app.drain_profiles(pending))
            throw std::runtime_error("Failed to drain GPU ray timings");
        for (const auto& frame : pending)
            collect(frame);
        if (saved != 1 + warm + frames) throw std::runtime_error("Incomplete ray timing sequence");
    }
    out.close();
    return result;
}

// Cross-check the data that the next pass will use for material lookup.
// Reconstruct the same world point from the ray and from the source triangle.
inline void validate(const fs::path& root, const StaticScene& scene,
                     const ProbeRaySettings& settings, Capture& gpu) {
    if (gpu.hits.size() != size_t(settings.grid.size()) * ProbeRaySettings::rays_per_probe ||
        gpu.directions.size() != gpu.hits.size())
        throw std::runtime_error("Incomplete GPU ray capture");
    std::vector<Mat4> matrices;
    auto draws = file(root / "ray-draws.csv");
    draws << "draw,object,material,mesh,triangles,mask,alpha,texture\n";
    constexpr std::array modes{"opaque", "mask", "blend"};
    for (const auto& draw : scene.draws) {
        auto& mat = draw.material;
        draws << matrices.size() << ',' << draw.object_id.value << ',' << mat.material_id.value
              << ',' << draw.mesh.id << ',' << scene.meshes.at(draw.mesh.id - 1).indices.size() / 3
              << ',' << unsigned(draw.ray_mask) << ',' << modes.at(size_t(mat.alpha.mode)) << ','
              << mat.texture.id << '\n';
        matrices.push_back(draw.matrix());
    }
    draws.close();
    for (uint32_t i = 0; i < settings.grid.size(); ++i) {
        const auto origin = settings.grid.center(i);
        for (uint32_t lane = 0; lane < ProbeRaySettings::rays_per_probe; ++lane) {
            const auto n    = size_t(i) * ProbeRaySettings::rays_per_probe + lane;
            const auto& hit = gpu.hits[n];
            if (!hit.hit()) continue;
            const auto& draw = scene.draws.at(hit.draw_index);
            const auto& mesh = scene.meshes.at(draw.mesh.id - 1);
            if (hit.object_id != draw.object_id || hit.material_id != draw.material.material_id ||
                hit.mask != draw.ray_mask || hit.primitive >= mesh.indices.size() / 3 ||
                hit.front_face > 1 || dot(hit.normal, gpu.directions[n]) > 1.e-5f)
                throw std::runtime_error("GPU hit cannot address source data at ray " +
                                         std::to_string(n));
            auto point = [&](size_t k) {
                const auto* p =
                    mesh.vertices.at(mesh.indices[3 * size_t(hit.primitive) + k]).position;
                return Vec3{p[0], p[1], p[2]};
            };
            const auto a     = point(0);
            const auto local = a + (point(1) + a * -1) * hit.u + (point(2) + a * -1) * hit.v;
            const auto delta = affine::point(matrices[hit.draw_index], local) +
                               (origin + gpu.directions[n] * hit.distance) * -1;
            const double error = std::sqrt(dot(delta, delta));
            if (!std::isfinite(error)) throw std::runtime_error("Non-finite GPU intersection");
            gpu.worldMax = std::max(gpu.worldMax, error);
            gpu.worldSum += error;
        }
    }
}

// Keep categories independent. A tie on a shared edge can agree on depth while
// returning a different primitive. Do not silently drop these observations.
enum Difference : uint8_t {
    miss        = 1,
    depth       = 2,
    object      = 4,
    triangle    = 8,
    material    = 16,
    mask        = 32,
    normal      = 64,
    barycentric = 128
};
inline constexpr std::array labels{"hit_miss", "distance", "object", "primitive",
                                   "material", "mask",     "normal", "barycentric"};
struct Comparison {
    static constexpr float tolerance = 2.e-5f;
    uint64_t cpuHits{}, gpuHits{}, different{};
    std::array<uint64_t, 8> counts{};
    double maxDistance{}, sumDistance{}, maxHitDelta{};
    uint64_t sameTriangle{}, tied{}, directionErrors{};
    double directionMax{};
    uint8_t compare(const ProbeRayHit& a, const ProbeRayHit& b) {
        cpuHits += a.hit();
        gpuHits += b.hit();
        uint8_t flags = 0;
        if (a.hit() != b.hit())
            flags |= miss;
        else if (a.hit()) {
            const auto delta = std::abs(a.distance - b.distance);
            maxHitDelta      = std::max(maxHitDelta, double(delta));
            if (delta > tolerance * std::max(1.f, a.distance)) flags |= depth;
            if (a.object_id != b.object_id || a.draw_index != b.draw_index) flags |= object;
            if (a.primitive != b.primitive) flags |= triangle;
            if (a.material_id != b.material_id) flags |= material;
            if (a.mask != b.mask) flags |= mask;
            auto close = [](float x, float y) { return std::abs(x - y) <= tolerance; };
            if (!close(a.normal.x, b.normal.x) || !close(a.normal.y, b.normal.y) ||
                !close(a.normal.z, b.normal.z) || a.front_face != b.front_face)
                flags |= normal;
            if (!(flags & (object | triangle))) {
                ++sameTriangle;
                maxDistance = std::max(maxDistance, double(delta));
                sumDistance += delta;
                if (!close(a.u, b.u) || !close(a.v, b.v)) flags |= barycentric;
            } else if (!(flags & depth))
                ++tied;
        }
        different += flags != 0;
        for (size_t i = 0; i < counts.size(); ++i)
            counts[i] += (flags >> i) & 1;
        return flags;
    }
};
inline void dump(const fs::path& path, const Hits& hits) {
    static_assert(sizeof(ProbeRayHit) == 48 && std::endian::native == std::endian::little);
    auto stream = file(path);
    stream.write(reinterpret_cast<const char*>(hits.data()),
                 std::streamsize(hits.size() * sizeof(ProbeRayHit)));
    stream.close();
}

inline Comparison report(const fs::path& root, const std::string& scene,
                         const ProbeRaySettings& settings, const trace::PathTracer& tracer,
                         const Capture& gpu) {
    const auto begin = std::chrono::steady_clock::now();
    const auto cpu   = tracer.trace_probe_rays(settings, gpu.directions);
    const auto elapsed =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (cpu.size() != gpu.hits.size() || cpu.empty())
        throw std::runtime_error("Ray comparison sizes disagree");
    const auto& grid  = settings.grid;
    const auto& stats = gpu.stats;
    Comparison metrics;
    auto errors = file(root / "ray-errors.csv");
    errors << "probe,lane,flags,cpu_draw,gpu_draw,cpu_primitive,gpu_primitive,cpu_distance,gpu_"
              "distance\n";
    auto directions = file(root / "directions.bin");
    for (uint32_t index = 0; index < grid.size(); ++index) {
        const auto basis     = trace::probe_directions(settings, index);
        const auto* captured = gpu.directions.data() + size_t(index) * basis.size();
        directions.write(reinterpret_cast<const char*>(captured), sizeof(basis));
        for (uint32_t lane = 0; lane < basis.size(); ++lane) {
            const auto n         = index * basis.size() + lane;
            const auto delta     = captured[lane] + basis[lane] * -1;
            const double error   = std::sqrt(dot(delta, delta));
            metrics.directionMax = std::max(metrics.directionMax, error);
            metrics.directionErrors += error > Comparison::tolerance;
            const auto& a = cpu[n];
            const auto& b = gpu.hits[n];
            if ((!b.hit() && b != ProbeRayHit{}) ||
                (b.hit() &&
                 (b.draw_index >= stats.instances || !std::isfinite(b.distance) ||
                  b.distance >= settings.max_distance || !std::isfinite(b.u) ||
                  !std::isfinite(b.v) || b.u < -.0001f || b.v < -.0001f || b.u + b.v > 1.0001f ||
                  !is_finite(b.normal) || std::abs(dot(b.normal, b.normal) - 1.f) > .001f ||
                  !(settings.mask & b.mask))))
                throw std::runtime_error("Invalid GPU ray at " + std::to_string(n));
            const auto flags = metrics.compare(a, b);
            if (flags)
                errors << index << ',' << lane << ',' << unsigned(flags) << ',' << a.draw_index
                       << ',' << b.draw_index << ',' << a.primitive << ',' << b.primitive << ','
                       << a.distance << ',' << b.distance << '\n';
        }
    }
    directions.close();
    errors.close();
    dump(root / "cpu-rays.bin", cpu);
    dump(root / "gpu-rays.bin", gpu.hits);
    auto csv = file(root / "ray-comparison.csv");
    csv << "metric,value\n";
    auto record = [&](const char* key, auto value) { csv << key << ',' << value << '\n'; };
    record("width", grid.counts[0]);
    record("height", grid.counts[1]);
    record("depth", grid.counts[2]);
    record("origin_x", grid.origin.x);
    record("origin_y", grid.origin.y);
    record("origin_z", grid.origin.z);
    record("spacing", grid.spacing);
    record("seed", settings.seed);
    record("pass", settings.pass);
    record("probes", grid.size());
    record("rays", cpu.size());
    record("meshes", stats.meshes);
    record("instances", stats.instances);
    record("triangles", tracer.stats().triangles);
    record("unique_triangles", tracer.stats().unique_triangles);
    record("bottom_bytes", stats.bottom_bytes);
    record("top_bytes", stats.top_bytes);
    record("scratch_bytes", stats.scratch_bytes);
    record("hit_bytes", stats.hit_bytes);
    record("cpu_ms", elapsed);
    record("cpu_hits", metrics.cpuHits);
    record("gpu_hits", metrics.gpuHits);
    record("different", metrics.different);
    record("same_triangle", metrics.sameTriangle);
    record("same_distance_different_id", metrics.tied);
    record("direction_max", metrics.directionMax);
    record("direction_errors", metrics.directionErrors);
    record("decoded_alpha_maps", gpu.decodedAlpha);
    record("reconstruction_mean", metrics.gpuHits ? gpu.worldSum / metrics.gpuHits : 0);
    record("reconstruction_max", gpu.worldMax);
    record("tolerance", Comparison::tolerance);
    record("distance_mae", metrics.sameTriangle ? metrics.sumDistance / metrics.sameTriangle : 0);
    record("distance_max", metrics.maxDistance);
    record("all_hits_distance_max", metrics.maxHitDelta);
    for (size_t i = 0; i < labels.size(); ++i)
        record(labels[i], metrics.counts[i]);
    csv.close();
    std::ostringstream info;
    info << "Scene " << std::quoted(scene) << "\n"
         << stats.meshes << " BLAS   " << stats.instances << " objects   " << grid.counts[0] << "x"
         << grid.counts[1] << "x" << grid.counts[2] << " probes   " << cpu.size() << " rays\n"
         << "CPU hits " << metrics.cpuHits << "   GPU hits " << metrics.gpuHits
         << "   GPU sky misses " << (cpu.size() - metrics.gpuHits) << "\n"
         << "Different rays " << metrics.different << "   agreement " << std::fixed
         << std::setprecision(6) << 100. * double(cpu.size() - metrics.different) / cpu.size()
         << "%\n";
    for (size_t i = 0; i < labels.size(); ++i)
        info << labels[i] << ' ' << metrics.counts[i] << "   ";
    info << "\nSame-triangle distance MAE " << std::scientific
         << (metrics.sameTriangle ? metrics.sumDistance / metrics.sameTriangle : 0.) << "   max "
         << metrics.maxDistance << "\n"
         << "Direction max " << metrics.directionMax << "   above tolerance "
         << metrics.directionErrors << "   equal-depth ID differences " << metrics.tied << "\n"
         << "GPU hit reconstruction max " << gpu.worldMax << "   mean "
         << (metrics.gpuHits ? gpu.worldSum / metrics.gpuHits : 0) << "\n";
    auto log = file(root / "run.txt");
    log << info.str();
    log.close();
    std::cout << info.str() << "Output " << root.string() << "\n";
    return metrics;
}
}  // namespace reference::rays
