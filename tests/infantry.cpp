#include "infantry.h"

#include <array>
#include <iostream>
#include <string>

#include "assets/library.h"

using namespace battlefield;

// Check the weighted vertex in each mesh-space pose against the shared LOD bounds.
bool fits(const Uniform& spec, const assets::Geometry& mesh, std::span<const engine::Mat4> poses) {
    bool blended = false;
    for (const auto& v : mesh.vertices) {
        for (auto joint : v.joints)
            if (joint >= joints) return false;
        blended |= v.weights[1] > 0;
        const auto& p = v.position;
        for (size_t i = 0; i < poses.size(); i += joints) {
            auto axis = [&](size_t a) {
                float value = 0;
                for (unsigned k = 0; k < 4; ++k) {
                    const auto& m = poses[i + v.joints[k]];
                    value += v.weights[k] *
                             (m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a]);
                }
                return value;
            };
            const engine::Vec3 d{axis(0), axis(1) - spec.center_y, axis(2)};
            if (!(dot(d, d) <= spec.radius * spec.radius)) return false;
        }
    }
    return blended;
}

int main() {
    assets::Library library(ASSET_DIR);
    const auto poses = gait();
    auto combat      = poses;
    add_actions(combat);
    if (combat.size() != 4 * frames * joints) return 1;
    for (auto spec : uniforms) {
        for (const auto* suffix : {".gltf", "_far.gltf"}) {
            const auto path  = std::string("battlefield/") + spec.mesh + suffix;
            const auto mesh  = library.mesh(path);
            Uniform extended = spec;
            extended.radius *= melee_bounds;
            if (!mesh || !fits(spec, *mesh, poses) || !fits(extended, *mesh, combat)) {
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
