#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "engine/engine.h"
#include "shadow_capture.h"

namespace bench {
// A repeatable workload in front of the selected authored view. Its origin
// stays fixed when the interactive camera moves. Every fourth light is a spot.
struct LightRig {
    std::vector<engine::PointLight> points;
    std::vector<engine::SpotLight> spots;

    void update(engine::Lighting& lighting, const engine::Camera& anchor, float aspect,
                float radius, unsigned count, bool overlap, float phase) {
        if (!count) return;
        points.clear();
        spots.clear();
        using engine::Vec3;
        constexpr Vec3 colors[] = {
            {1, .23f, .08f}, {.1f, .48f, 1}, {.2f, 1, .56f}, {1, .52f, .17f}, {.62f, .18f, 1}};
        const auto axes   = engine::camera_basis(anchor.yaw, anchor.pitch);
        const float reach = std::min({radius * 2.25f, anchor.farthest * .9f, 32.f});
        // Low-discrepancy positions make the first N lights identical at larger counts.
        auto sequence = [](unsigned i, unsigned base) {
            float value = 0, weight = 1;
            while (i) {
                weight /= base;
                value += weight * float(i % base);
                i /= base;
            }
            return value;
        };
        for (unsigned i = 1; i <= count; ++i) {
            const float depth  = reach * (overlap ? .25f : (.05f + .93f * sequence(i, 5)));
            const float height = depth / anchor.focal_length;
            const float width  = height * aspect;
            const float dx     = overlap ? 0 : 2 * sequence(i, 2) - 1;
            const float dy     = overlap ? 0 : 2 * sequence(i, 3) - 1;
            const auto position =
                anchor.position + axes.forward * depth +
                axes.right * (width * (dx + .12f * std::sin(phase + i))) +
                axes.up * (height * (dy + .1f * std::cos(phase * .8f + i * .27f)));
            const float range = overlap ? reach * 1.5f : reach * (.055f + .075f * sequence(i, 7));
            const float power = range * range * (overlap ? .06f / count : .24f);
            const auto intensity = colors[i % std::size(colors)] * power;
            if (i % 4 == 0) {
                const auto direction = axes.forward + axes.right * (.6f * std::sin(phase + i)) +
                                       axes.up * (.6f * std::cos(phase * .6f + i));
                spots.push_back({position, intensity, range, direction, .27f, .61f, {i}});
            } else
                points.push_back({position, intensity, range, {i}});
        }
        lighting.points = points;
        lighting.spots  = spots;
    }
};

// Synchronous readbacks must occur after the last timed sample.
inline void compare(engine::Engine& app, const engine::Camera& camera,
                    std::span<const engine::Draw> draws, engine::Lighting lighting) {
    using namespace engine;
    // Both reference images must use exactly the same sample positions.
    lighting.temporal_aa   = false;
    lighting.temporal_view = TemporalView::color;
    HdrImage clustered, reference;
    lighting.light_mode = LightMode::clustered;
    render_tools::warm_shadows(app, camera, draws, lighting);
    if (!app.render(camera, draws, {}, lighting, nullptr, {}, &clustered))
        throw std::runtime_error("Clustered HDR capture failed");
    const auto plan = app.inspect_graph().plan;
    if (std::ranges::none_of(plan.steps,
                             [](const auto& s) { return s.name == "Light assignment"; }))
        throw std::runtime_error("Clustered assignment did not execute");
    lighting.light_mode = LightMode::all;
    if (!app.render(camera, draws, {}, lighting, nullptr, {}, &reference) ||
        reference.width != clustered.width || reference.height != clustered.height ||
        reference.rgba.empty())
        throw std::runtime_error("Missing or mismatched all-lights HDR capture");

    constexpr float tolerance = .001f;
    float worst = 0, peak = 0;
    double sum       = 0;
    size_t different = 0, failed = 0;
    for (size_t i = 0; i < reference.rgba.size(); ++i) {
        float e = std::abs(clustered.rgba[i] - reference.rgba[i]);
        if (!std::isfinite(e)) throw std::runtime_error("Non-finite HDR sample");
        peak  = std::max(peak, reference.rgba[i]);
        worst = std::max(worst, e);
        different += e != 0;
        failed += e > tolerance;
        sum += double(e) * e;
    }
    std::cout << std::defaultfloat << std::setprecision(8) << "Linear HDR " << reference.width
              << "x" << reference.height << "   max abs " << worst << "   RMS "
              << std::sqrt(sum / reference.rgba.size()) << "   peak " << peak
              << "   different channels " << different << "   over " << tolerance << " " << failed
              << "/" << reference.rgba.size() << "\n";
    if (failed) throw std::runtime_error("Clustered lighting exceeds the linear HDR tolerance");
}

struct ClusterSamples {
    engine::profile::ClusterStats first{};
    uint64_t samples{}, active{}, occupied{}, refs{}, overflow{};
    uint32_t peak{};
    void add(const engine::profile::ClusterStats& s) {
        if (samples == 0) first = s;
        ++samples;
        active += s.active;
        occupied += s.occupied;
        refs += s.references;
        overflow += s.overflow;
        peak = std::max(peak, s.maximum);
    }
    void print(size_t expected) const {
        if (!samples) return;
        if (samples != expected || !active) throw std::runtime_error("Incomplete cluster counters");
        std::cout << "Cluster grid " << first.tiles_x << "x" << first.tiles_y << "x" << first.slices
                  << "   lights " << first.lights << "   unbounded " << first.unbounded
                  << "   mask groups per cluster " << first.group_capacity << "\n"
                  << "Clusters per frame   active " << double(active) / samples << "   occupied "
                  << double(occupied) / samples << "   mean lights per active "
                  << double(refs) / active << "   maximum " << peak << "   overflow "
                  << double(overflow) / samples << "\n"
                  << "Cluster bytes per slot   lights " << first.light_bytes << "   pyramid "
                  << first.pyramid_bytes << "   lists " << first.list_bytes << "   diagnostic copy "
                  << first.readback_bytes << "\n";
    }
};
}  // namespace bench
