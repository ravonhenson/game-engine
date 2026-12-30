#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "engine/camera.h"
#include "engine/scene.h"

namespace engine {
// Metadata from the same active scene as the draw list. Bounds include
// node transforms, and the triangle count includes repeated instances.
struct ModelInfo {
    struct View {
        std::string name;
        Camera camera;
    };
    struct Directional {
        Vec3 direction, radiance;
        LightId light_id{};
    };
    std::vector<View> views;
    std::vector<PointLight> points;
    std::vector<Directional> directionals;
    Vec3 min{}, max{};
    uint64_t triangles{};
    std::vector<SpotLight> spots;
};
}  // namespace engine
