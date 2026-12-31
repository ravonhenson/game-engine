#pragma once
#include <map>
#include <unordered_map>

#include "engine/engine.h"
#include "engine/hierarchy.h"
#include "engine/probe_rays.h"

namespace project_view {
using namespace engine;
using namespace engine::project;

Camera scene_camera(const Scene& scene, const Hierarchy& tree);
Pose camera_pose(const Camera&, const Mat4& parent_inverse);
inline constexpr Camera home{{5, 3.5f, 8}, -32 * radians, -16 * radians};

class View {
public:
    explicit View(Engine& app);
    bool play(const Scene&, const char* capture = nullptr);
    bool draw(const Scene&, const Hierarchy&, Camera camera, const char* capture = nullptr,
              bool grid = false);
    const std::string& warning() const { return warning_; }
    void refresh();

private:
    void initialize();
    Engine& app_;
    ProbeSequence probes_;
    Texture white_;
    Mesh grid_;
    std::array<Mesh, 3> shapes_;
    template <typename T>
    struct Cached {
        T value{};
        std::string error;
    };
    std::map<std::string, Cached<Mesh>> meshes_;
    std::map<std::string, Cached<Texture>> textures_;
    std::map<std::string, Cached<std::vector<Draw>>> models_;
    std::vector<Draw> items_;
    std::vector<PointLight> points_;
    std::vector<SpotLight> spots_;
    // One entity can carry multiple types of light.
    struct LightIds {
        LightId sun, point, spot;
    };
    std::unordered_map<Id, LightIds> lightIds_;
    // A single entity may reference several mesh parts from a shared model.
    std::unordered_map<Id, std::vector<ObjectId>> objectIds_;
    std::string warning_;
};
}  // namespace project_view
