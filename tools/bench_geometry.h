#pragma once
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

#include "engine/engine.h"
#include "shadow_capture.h"

namespace bench {
inline void printGeometry(const engine::profile::GeometryStats& g) {
    std::cout << "Geometry tables   meshes " << g.meshes << "   materials " << g.materials
              << "   pages " << g.pages << "   buffer bytes " << g.buffer_bytes
              << "   previous depth " << g.previous_depth << "   reused groups " << g.reused_groups
              << "\n";
    auto print = [](const std::string& name, const engine::profile::GeometryCounts& c) {
        std::cout << name << "   calls " << c.calls << "   draws " << c.draws << "   objects "
                  << c.objects << "   triangles " << c.triangles << "\n";
    };
    print("Camera", g.camera);
    if (g.prepass.calls) print("Prepass", g.prepass);
    if (g.local_shadows.calls) print("Local shadows", g.local_shadows);
    for (uint32_t i = 0; i < g.shadows.size(); ++i)
        if (g.shadows[i].calls) print("Shadow " + std::to_string(i), g.shadows[i]);
}

// Replay matching camera pairs with a fresh history. The second frame tests
// both motion and visibility changes, with no readback in the timed samples.
inline void compareGeometry(engine::Engine& app, const engine::Camera& start,
                            std::span<const engine::Draw> draws, engine::Lighting lighting) {
    using namespace engine;
    const auto mode =
        lighting.geometry == GeometryMode::automatic ? GeometryMode::gpu : lighting.geometry;
    constexpr float tolerance = .001f;
    double squared            = 0;
    size_t failed = 0, channels = 0, different = 0;
    float worst      = 0;
    const float step = std::max(.025f, lighting.shadow_extent * .007f);
    const auto basis = camera_basis(start.yaw, start.pitch);
    Camera prior     = start;
    for (float turn : {0.f, .17f, -.31f, .55f}) {
        auto eye = start;
        eye.yaw += turn;
        eye.position = eye.position + basis.forward * (turn * step * 4);
        auto sample  = [&](GeometryMode selected) {
            lighting.geometry = selected;
            render_tools::warm_shadows(app, prior, draws, lighting);
            app.reset_history();
            HdrImage image;
            if (!app.render(prior, draws, {}, lighting) ||
                !app.render(eye, draws, {}, lighting, nullptr, {}, &image) || image.rgba.empty())
                throw std::runtime_error("Geometry HDR capture failed");
            const auto graph = app.inspect_graph();
            if (selected >= GeometryMode::gpu &&
                std::ranges::none_of(graph.plan.steps,
                                      [](const auto& s) { return s.name == "Geometry visibility"; }))
                throw std::runtime_error("GPU visibility did not execute");
            if (selected == GeometryMode::predict && graph.previous_depth + 1 != graph.submission)
                throw std::runtime_error("Previous depth was unavailable");
            return image;
        };
        const auto ref  = sample(GeometryMode::reference);
        const auto test = sample(mode);
        if (ref.width != test.width || ref.height != test.height ||
            ref.rgba.size() != test.rgba.size())
            throw std::runtime_error("Mismatched geometry captures");
        for (size_t i = 0; i < ref.rgba.size(); ++i) {
            const auto e = std::abs(test.rgba[i] - ref.rgba[i]);
            if (!std::isfinite(e)) throw std::runtime_error("Non-finite geometry sample");
            worst = std::max(worst, e);
            squared += double(e) * e;
            failed += e > tolerance;
            different += e != 0;
        }
        channels += ref.rgba.size();
        prior = eye;
    }
    std::cout << std::defaultfloat << "Linear HDR geometry   4 camera pairs   max abs " << worst
              << "   RMS " << std::sqrt(squared / channels) << "   different channels " << different
              << "   over " << tolerance << " " << failed << "/" << channels << "\n";
    if (failed) throw std::runtime_error("GPU geometry differs from the unculled reference");
}
}  // namespace bench
