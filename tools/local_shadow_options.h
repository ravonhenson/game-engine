#pragma once

#include <charconv>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string_view>

#include "engine/scene.h"

namespace render_tools {
// Identical controls for live benchmarking and reference captures. Source
// size is a scene property and is available in CPU-only builds too.
struct ShadowOptions {
    engine::LocalShadowSettings settings;
    std::optional<float> sourceRadius;
    static constexpr std::string_view filters[] = {"off", "hard", "pcf", "soft"};
    std::string_view name() const { return filters[unsigned(settings.filter)]; }
    bool enabled() const { return settings.filter != engine::LocalShadowFilter::off; }
    bool parse(std::string_view flag, int& i, int argc, char** argv) {
        auto argument = [&]() -> std::string_view {
            if (++i >= argc) throw std::invalid_argument("Missing local shadow option value");
            return argv[i];
        };
        auto value = [&](auto& dest, auto low, auto high) {
            const auto s      = argument();
            auto end          = s.data() + s.size();
            const auto result = std::from_chars(s.data(), end, dest);
            if (result.ec != std::errc{} || result.ptr != end || !(dest >= low && dest <= high))
                throw std::invalid_argument("Invalid local shadow option or source size");
        };
        if (flag == "--local-shadows") {
            const auto s = argument();
            for (unsigned k = 0; k < 4; ++k)
                if (s == filters[k]) {
                    settings.filter = engine::LocalShadowFilter(k);
                    return true;
                }
            throw std::invalid_argument("Expected --local-shadows off, hard, pcf or soft");
        }
        if (flag == "--source-radius") {
            float r{};
            value(r, 0.f, std::numeric_limits<float>::max());
            sourceRadius = r;
        } else if (flag == "--shadow-tile") {
            value(settings.tile_size, 128u, 512u);
            if (settings.tile_size != 128 && settings.tile_size != 256 && settings.tile_size != 512)
                throw std::invalid_argument("Expected --shadow-tile 128, 256 or 512");
        } else if (flag == "--shadow-updates")
            value(settings.max_updates, 1u, 4u);
        else if (flag == "--shadow-samples")
            value(settings.samples, 4u, 64u);
        else if (flag == "--shadow-bias")
            value(settings.bias, 0.f, 16.f);
        else
            return false;
        return true;
    }
    template <class Lights>
    void sizeSources(Lights& source) const {
        if (!sourceRadius) return;
        for (auto& p : source.points)
            p.source_radius = *sourceRadius;
        for (auto& p : source.spots)
            p.source_radius = *sourceRadius;
    }
    void write(std::ostream& out) const {
        if (sourceRadius) out << " --source-radius " << *sourceRadius;
        if (enabled() || settings.samples != engine::LocalShadowSettings{}.samples)
            out << " --local-shadows " << name() << " --shadow-tile " << settings.tile_size
                << " --shadow-updates " << settings.max_updates << " --shadow-samples "
                << settings.samples << " --shadow-bias " << settings.bias;
    }
};
}  // namespace render_tools
