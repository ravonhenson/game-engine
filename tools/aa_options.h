#pragma once

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/scene.h"

namespace render_tools {
// Common switches for the benchmark, globe and battlefield viewers. Keep
// fixed measurements on their original baseline unless the user opts in.
struct AntiAliasing {
    enum class Mode { automatic, off, spatial, temporal };
    Mode mode                 = Mode::automatic;
    engine::TemporalView view = engine::TemporalView::color;
    float scale               = 1;

    bool parse(std::string_view flag, int& i, int argc, char** argv) {
        if (flag == "--no-aa") {
            mode = Mode::off;
            return true;
        }
        if (flag != "--aa" && flag != "--taa-view" && flag != "--scale") return false;
        if (++i == argc) throw std::invalid_argument("Missing value for " + std::string(flag));
        const std::string_view value = argv[i];
        if (flag == "--aa") {
            if (value == "off")
                mode = Mode::off;
            else if (value == "spatial")
                mode = Mode::spatial;
            else if (value == "temporal")
                mode = Mode::temporal;
            else
                throw std::invalid_argument("Expected --aa off, spatial or temporal");
        } else if (flag == "--scale") {
            size_t used{};
            scale = std::stof(std::string(value), &used);
            if (used != value.size() || !(scale >= .5f && scale <= 1.f))
                throw std::invalid_argument("Expected --scale between 0.5 and 1");
        } else {
            using enum engine::TemporalView;
            if (value == "color")
                view = color;
            else if (value == "motion")
                view = motion;
            else if (value == "rejection")
                view = rejection;
            else if (value == "weight")
                view = weight;
            else
                throw std::invalid_argument(
                    "Expected --taa-view color, motion, rejection or weight");
        }
        return true;
    }
    void select(bool interactive) {
        const bool debug = view != engine::TemporalView::color;
        if (mode == Mode::automatic) mode = interactive || debug ? Mode::temporal : Mode::spatial;
        if (debug && mode != Mode::temporal)
            throw std::invalid_argument("--taa-view requires temporal AA");
    }
    bool temporal() const { return mode == Mode::temporal; }
    const char* name() const {
        return temporal() ? "temporal" : mode == Mode::off ? "off" : "spatial";
    }
    void apply(engine::Lighting& lighting) const {
        lighting.antialiasing  = mode != Mode::off;
        lighting.temporal_aa   = temporal();
        lighting.temporal_view = view;
        lighting.render_scale  = scale;
    }
    void toggle() {
        mode = temporal() ? Mode::spatial : Mode::temporal;
        view = engine::TemporalView::color;
        std::cout << "AA " << name() << "\n";
    }
    void cycleView() {
        mode                          = Mode::temporal;
        view                          = engine::TemporalView((unsigned(view) + 1) % 4);
        constexpr const char* names[] = {"color", "motion", "rejection", "weight"};
        std::cout << "Temporal view " << names[unsigned(view)] << "\n";
    }
};
}  // namespace render_tools
