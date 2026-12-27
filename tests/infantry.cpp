#include "infantry.h"

#include <array>
#include <iostream>
#include <string>

#include "assets/mesh.h"

using namespace battlefield;

// Apply exactly one rigid joint as scene.vert does, before instance scale
// and yaw. The same sphere is used for both detail levels and all poses.
bool fits(const Uniform& spec, const assets::Geometry& mesh, std::span<const engine::Mat4> poses) {
    for (const auto& v : mesh.vertices) {
        if (v.joint >= joints) return false;
        const auto& p = v.position;
        for (size_t i = v.joint; i < poses.size(); i += joints) {
            const auto& m = poses[i];
            auto axis     = [&](int a) {
                return m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a];
            };
            engine::Vec3 d{axis(0), axis(1) - spec.center_y, axis(2)};
            if (!(dot(d, d) <= spec.radius * spec.radius)) return false;
        }
    }
    return true;
}

int main() {
    const auto poses = gait();
    for (auto spec : uniforms) {
        for (const auto* suffix : {".gltf", "_far.gltf"}) {
            const auto path = std::string(ASSET_DIR "battlefield/") + spec.mesh + suffix;
            assets::Geometry mesh;
            if (!assets::load_mesh(path.c_str(), mesh) || !fits(spec, mesh, poses)) {
                std::cerr << "Invalid infantry asset or culling bounds in " << path << '\n';
                return 1;
            }
        }
    }
    const Recording replay(2048, 30, 2026);
    std::vector<engine::Instance> start(replay.players()), later(start.size()),
        original(start.size());
    sample_armies(replay, .5, later, true);
    sample_armies(replay, 0, start, true);
    sample_armies(replay, 0, original, false);
    std::array<bool, 2 * uniforms.size()> used{};
    for (size_t i = 0; i < start.size(); ++i) {
        const auto model = start[i].model;
        const auto& a    = start[i].position;
        const auto& b    = original[i].position;
        if (model >= used.size() || model != later[i].model || model % 2 != original[i].model ||
            a.x != b.x || a.y != b.y || a.z != b.z || start[i].pose != original[i].pose) {
            std::cerr << "Uniform changed identity or replay state for player " << i + 1 << '\n';
            return 1;
        }
        used[model] = true;
    }
    for (bool present : used)
        if (!present) return 1;
}
