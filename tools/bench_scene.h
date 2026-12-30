#pragma once
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string>

#include "engine/model_info.h"

namespace bench {
namespace fs = std::filesystem;
inline fs::path modelPath(const std::string& scene) {
    const fs::path base = "build/benchmarks";
    if (scene == "sponza" || scene == "bistro" || scene == "interior")
        return base / "cooked" / (scene + ".emodel");
    const char* sample = scene == "helmet"    ? "FlightHelmet"
                         : scene == "boombox" ? "BoomBox"
                         : scene == "spheres" ? "MetalRoughSpheres"
                         : scene == "normals" ? "NormalTangentTest"
                         : scene == "mirror"  ? "NormalTangentMirrorTest"
                         : scene == "uv"      ? "TextureCoordinateTest"
                                              : nullptr;
    if (sample) return base / "Khronos" / sample / "glTF" / (std::string(sample) + ".gltf");
    return scene;
}
inline const char* panoramaPath(const std::string& scene, bool studio) {
    const char* panorama = nullptr;
    if (!studio && scene == "bistro")
        panorama = "build/benchmarks/ORCA/Bistro_v5_2/san_giuseppe_bridge_4k.hdr";
    if (!studio && scene == "sponza")
        panorama = "build/benchmarks/Intel/main_sponza/textures/kloppenheim_05_4k.hdr";

    return panorama;
}
inline float fit(engine::ModelInfo& info, float aspect, bool spheres) {
    const auto half    = (info.max + info.min * -1.f) * .5f;
    const float radius = std::max(.001f, std::sqrt(dot(half, half)));
    if (info.views.empty()) {
        engine::Camera eye;
        // Frame the projected bounds. A bounding sphere wastes much of the
        // viewport on the flat normal-map and UV test charts.
        const float distance =
            half.z +
            std::max(radius * .05f, 1.12f * eye.focal_length * std::max(half.y, half.x / aspect));
        eye.position = (info.max + info.min) * .5f + engine::Vec3{0, 0, distance};
        eye.nearest  = radius * .01f;
        eye.farthest = distance + radius * 20;
        if (spheres) {
            // The two labeled grids are back-to-back. Stop halfway between
            // them for each inspection view. The third view shows both.
            auto front     = eye;
            front.farthest = distance;
            auto back      = front;
            back.position.z -= 2 * distance;
            back.yaw = std::acos(-1.f);
            info.views.push_back({"Silver grid", front});
            info.views.push_back({"Gold grid", back});
        }
        info.views.push_back({"Bounds", eye});
    } else {
        // The Bistro FBX cameras start at 1 mm. Give 32-bit forward depth
        // enough precision for distant railings and decals.
        for (auto& v : info.views) {
            v.camera.nearest =
                std::max(v.camera.nearest, std::min(.05f, v.camera.farthest * .001f));
        }
    }
    return radius;
}

// Apply the same unit conversion and light selection for both renderers.
// The returned spans borrow the caller's metadata. Apply once after importing.
inline void lightScene(engine::Lighting& light, engine::ModelInfo& info, float radius,
                       const std::string& scene, bool studio) {
    light.shadow_extent    = std::max(.1f, radius);
    light.cascaded_shadows = radius > 12;
    if (!light.cascaded_shadows) light.shadow_center = (info.max + info.min) * .5f;
    if (scene == "sponza") {
        light.sun_direction = {-.35f, 1.f, .38f};
        light.shadow_extent = 20;
    }
    if (scene == "bistro") light.shadow_extent = 72;
    if (scene == "interior") light.shadow_extent = 25;
    // Preserve source colors, positions and relative intensities. The engine's
    // tonemapper operates in scene units, so calibrate lux and candela per view.
    if (!studio && scene == "bistro") {
        if (info.directionals.size() != 1) throw std::runtime_error("Expected the ORCA sun");
        const auto& sun     = info.directionals.front();
        light.sun_direction = sun.direction;
        light.sun_id        = sun.light_id;
        light.sun_radiance  = sun.radiance * (1.f / 16000);
        light.environment   = .68f;
    }
    if (!studio && scene == "interior") {
        if (info.points.size() != 4) throw std::runtime_error("Expected four ORCA point lights");
        light.sun_radiance = {};
        light.shadows      = false;
        light.environment  = .22f;
        for (auto& point : info.points)
            point.intensity = point.intensity * (1.f / 2200);
        light.points = info.points;
    }
    if (!studio && modelPath(scene).string() == scene) {
        light.points = info.points;
        light.spots  = info.spots;
    }
}
}  // namespace bench
