#pragma once

#include "aa_options.h"

namespace render_tools {
struct RenderOptions : AntiAliasing {
    engine::GeometryMode geometry             = engine::GeometryMode::automatic;
    static constexpr std::string_view names[] = {"auto", "legacy", "reference",
                                                 "gpu",  "hiz",    "predict"};
    std::string_view geometryName() const { return names[unsigned(geometry)]; }

    bool parse(std::string_view flag, int& i, int argc, char** argv) {
        if (flag != "--geometry") return AntiAliasing::parse(flag, i, argc, argv);
        if (++i < argc) {
            for (unsigned j = 0; j < std::size(names); ++j) {
                if (names[j] != argv[i]) continue;
                geometry = engine::GeometryMode(j);
                return true;
            }
        }
        throw std::invalid_argument(
            "Expected --geometry auto, legacy, reference, gpu, hiz or predict");
    }
    void apply(engine::Lighting& lighting) const {
        AntiAliasing::apply(lighting);
        lighting.geometry = geometry;
    }
};
}  // namespace render_tools
