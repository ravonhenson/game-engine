#pragma once
#include <algorithm>
#include <numbers>

#include "field.h"
#include "siege/match.h"

namespace battlefield {
class Melee {
public:
    explicit Melee(engine::Engine& app)
        : field(app, true), grit{app.load_mesh("block.gltf"), {app.load_texture("stone.png")}, {}} {
        if (!grit.mesh.id || !grit.material.texture.id)
            throw std::runtime_error("missing impact material");
        add_actions(field.poses);
        for (auto& model : field.models)
            model.radius *= melee_bounds;
    }

    void sample(const siege::Round& current, const siege::Round& previous, double alpha,
                std::span<engine::Instance> units, float seconds) {
        using siege::Match;
        if (&current == &previous)
            still(*current.movement, units);
        else if (!interpolate(*previous.movement, *current.movement, alpha, units))
            throw std::logic_error("nonconsecutive match frames");
        equip(units);
        field.animate(seconds);
        draws = field.field;
        for (size_t i = 0; i < units.size(); ++i) {
            auto& unit    = units[i];
            const auto& f = current.fighters[i];
            if (i < 2) {
                unit.model = uint32_t(i);
                unit.scale = 1.12f;
            }
            if (f.down) {
                const unsigned age = std::min(Match::recovery - f.down, f.down);
                unit.pose          = 3 * frames + std::min(frames - 1, age * 3);
                unit.yaw           = (i % 2) * std::numbers::pi_v<float>;
            } else if (f.cooldown && f.target) {
                const auto delta = units[f.target - 1].position + unit.position * -1;
                unit.yaw         = std::atan2(delta.x, delta.z);
                unit.pose        = 2 * frames + (Match::swing - f.cooldown) * frames / Match::swing;
            }
            if (f.hurt) impacts(unit.position, unsigned(i), f.hurt, f.down != 0);
        }
    }
    Field field;
    std::vector<engine::Draw> draws;

private:
    engine::Draw grit;
    void impacts(engine::Vec3 feet, unsigned index, unsigned hurt, bool down) {
        // World-space sparks follow a ballistic arc. Add earth chips on a fall.
        const float t = float(siege::Match::flash - hurt) / siege::tick_rate;
        for (unsigned j = 0; j < (down ? 7u : 3u) && draws.size() < field.field.size() + 144; ++j) {
            auto& fleck       = draws.emplace_back(grit);
            const float a     = 2.4f * j + index;
            const bool dust   = j >= 3;
            const float r     = (dust ? .16f : .055f) * (1.f - 3.8f * t);
            const float reach = .17f + 2.4f * t;
            fleck.position =
                feet + engine::Vec3{reach * std::sin(a), (dust ? .06f : 1.14f) + t * (2.f - 6 * t),
                                    reach * std::cos(a)};
            fleck.scale                 = {r * .63f, r, dust ? r : 2.6f * r};
            fleck.yaw                   = a;
            fleck.material.parameters.z = dust ? -2 : -1;
        }
    }
};
}  // namespace battlefield
