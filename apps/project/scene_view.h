#pragma once
#include <map>

#include "engine/engine.h"
#include "engine/project.h"

namespace project_view {
using namespace engine;
using namespace engine::project;

constexpr float radians = .017453292519943295f;
Quaternion rotation(Vec3 degrees);
Camera scene_camera(const Scene& scene);
inline constexpr Camera home{{5, 3.5f, 8}, -32 * radians, -16 * radians};

class View {
public:
    explicit View(Engine& app);
    bool draw(const Scene&, Camera camera, const char* capture = nullptr, bool grid = false);
    const std::string& warning() const { return warning_; }
    void refresh();

private:
    void initialize();
    Engine& app_;
    Texture white_;
    Mesh grid_;
    std::array<Mesh, 3> shapes_;
    std::map<std::string, Mesh> meshes_;
    std::map<std::string, Texture> textures_;
    std::vector<Draw> items_;
    std::string warning_;
};
}  // namespace project_view
