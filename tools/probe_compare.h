#pragma once

#include <array>
#include <sstream>

#include "path_compare.h"
#include "path_output.h"
#include "styles.h"

namespace reference {
inline engine::ProbeGrid fitProbes(const engine::ModelInfo& scene, uint32_t resolution) {
    const auto extent = scene.max + scene.min * (-1.f);
    const float span  = std::max({extent.x, extent.y, extent.z});
    if (!(span > 0 && std::isfinite(span)))
        throw std::invalid_argument("Invalid scene bounds for probe volume");
    // Enclose every face with actual probe centers. Merely extending the
    // lookup boundary beyond the mesh can leave all eight probes in a solid.
    const float spacing = span / (resolution - 1.75f);
    auto axis           = [&](float size) {
        return std::clamp(uint32_t(std::ceil(size / spacing + 1.75f)), 2u, resolution);
    };
    const auto w = axis(extent.x), h = axis(extent.y), d = axis(extent.z);
    const auto center = (scene.min + scene.max) * .5f;
    const auto origin = center + Vec3{float(w - 1), float(h - 1), float(d - 1)} * (-.5f * spacing);
    return {origin, spacing, {w, h, d}};
}

struct ProbeCheckpoint {
    uint32_t update;
    Image control, feedback;
};

struct LiveProbes {
    std::shared_ptr<const engine::ProbeVolume> first, last, control, regularFirst;
    Image cold, accumulated, controlImage;
    std::vector<ProbeCheckpoint> checkpoints;
    uint32_t updates{};
};

struct ProbeComparison {
    struct Term {
        const char* name;
        engine::LightingView view;
        engine::trace::Layer layer;
        Image off{}, on{}, cold{}, control{};
    };
    using View  = engine::LightingView;
    using Layer = engine::trace::Layer;
    std::array<Term, 5> terms{{{"primary", View::direct, Layer::primary},
                               {"sky", View::diffuse_sky, Layer::diffuse_sky},
                               {"bounce", View::diffuse_bounce, Layer::diffuse_bounce},
                               {"emitters", View::diffuse_emitters, Layer::diffuse_emitters},
                               {"specular", View::reflected_specular, Layer::reflected_specular}}};
    Image beauty, coverage, first, controlBeauty, reflectedSky;
    std::vector<ProbeCheckpoint> checkpoints;

    void capture(Raster& renderer, engine::Lighting light,
                 std::shared_ptr<const engine::ProbeVolume> probes, const fs::path& root,
                 uint32_t frames, LiveProbes* live = nullptr) {
        // The cluster pass and local lights are identical with and without GI.
        light.light_mode = engine::LightMode::clustered;
        auto preview     = [&](const char* mode) {
            sandbox::Style style;
            for (auto effect : {sandbox::toon, sandbox::zine}) {
                style.effect           = effect;
                const std::string name = effect == sandbox::toon ? "toon" : "zine";
                renderer.preview(style.apply(light),
                                     (root / ("probe-" + name + "-" + mode + ".png")).string());
            }
        };
        for (auto& term : terms)
            term.off = renderer.sample(light, term.view);
        preview("off");
        std::ofstream timings;
        if (frames) {
            timings.exceptions(std::ios::failbit | std::ios::badbit);
            timings.open(root / "probe-timing.csv");
            timings << std::setprecision(9)
                    << "gi,submission,width,height,scene_gpu_ms,frame_gpu_ms,upload_bytes\n";
        }
        // Freeze the GPU observations for the contribution and style passes.
        // Their realistic HDR output must reproduce the live frames exactly.
        if (live) {
            light.probes = live->first;
            for (auto& term : terms)
                term.cold = renderer.sample(light, term.view);
            first = renderer.sample(light, View::beauty);
            if (first.pixels != live->cold.pixels)
                throw std::runtime_error("Cold volume replay changed the live frame");
            preview("cold");
            if (live->control) {
                light.probes = live->control;
                for (auto& term : terms)
                    term.control = renderer.sample(light, term.view);
                controlBeauty = renderer.sample(light, View::beauty);
                if (controlBeauty.pixels != live->controlImage.pixels)
                    throw std::runtime_error("Control volume replay changed the live frame");
                preview("control");
                checkpoints = std::move(live->checkpoints);
            }
        }
        light.probes = std::move(probes);
        for (auto& term : terms)
            term.on = renderer.sample(light, term.view);
        reflectedSky = renderer.sample(light, View::reflected_sky);
        beauty       = renderer.sample(light, View::beauty);
        if (live && beauty.pixels != live->accumulated.pixels)
            throw std::runtime_error("Accumulated volume replay changed the live frame");
        if (!controlBeauty.pixels.empty()) {
            if (checkpoints.empty()) throw std::runtime_error("Missing feedback checkpoints");
            if (!live->regularFirst) {
                auto controlLight   = light;
                controlLight.probes = live->control;
                if (renderer.sample(controlLight, View::reflected_sky).pixels !=
                    reflectedSky.pixels)
                    throw std::runtime_error("Feedback changed reflected sky");
            }
            Image regularCold;
            if (live->regularFirst) {
                light.probes = live->regularFirst;
                regularCold  = renderer.sample(light, View::diffuse_bounce);
                light.probes = live->last;
            }
            for (const auto& term : terms) {
                if (term.view != View::diffuse_bounce) {
                    // Placement changes sky visibility for reflections as well as diffuse.
                    const bool fixed =
                        term.view == View::direct ||
                        (!live->regularFirst && term.view != View::reflected_specular);
                    if (fixed && term.on.pixels != term.control.pixels)
                        throw std::runtime_error(
                            "Live probes changed an unrelated light component");
                } else if (checkpoints.front().control.pixels !=
                               (live->regularFirst ? regularCold.pixels : term.cold.pixels) ||
                           checkpoints.front().feedback.pixels != term.cold.pixels ||
                           checkpoints.back().control.pixels != term.control.pixels ||
                           checkpoints.back().feedback.pixels != term.on.pixels)
                    throw std::runtime_error("Feedback replay changed a captured bounce image");
            }
        }
        coverage = renderer.sample(light, View::probe_coverage);
        preview("on");
        if (frames) {
            renderer.time(light, frames, timings);
            timings.close();
        }
    }

    void compare(const fs::path& root, const engine::trace::PathTracer& tracer,
                 const Capture& baseline, const Image& reference, float exposure,
                 float skyStart) const {
        const auto visible = tracer.coverage();
        std::ostringstream metrics;
        metrics << std::setprecision(9)
                << "layer,opaque_pixels,rmse_rgb,mae_rgb,max_abs,reference_luminance,vulkan_"
                   "luminance\n";
        auto common = [&](size_t i) { return visible[i] == 1 && baseline.coverage[i] > .999f; };
        auto compareTerm = [&](const std::string& name, const Image& ref, const Image& off,
                               const Image& on, const Image& cold, const Image& control) {
            Error a, b, c, d;
            for (size_t i = 0; i < visible.size(); ++i)
                if (common(i)) {
                    a.add(ref.pixels[i], off.pixels[i]);
                    b.add(ref.pixels[i], on.pixels[i]);
                    if (!cold.pixels.empty()) c.add(ref.pixels[i], cold.pixels[i]);
                    if (!control.pixels.empty()) d.add(ref.pixels[i], control.pixels[i]);
                }
            a.write(metrics, (name + "_off").c_str());
            b.write(metrics, (name + "_on").c_str());
            if (!cold.pixels.empty()) {
                c.write(metrics, (name + "_cold").c_str());
                save(root / ("probe-cold-" + name), cold, exposure);
            }
            if (!control.pixels.empty()) {
                d.write(metrics, (name + "_control").c_str());
                save(root / ("probe-control-" + name), control, exposure);
            }
            if (name != "beauty") {
                save(root / ("probe-reference-" + name), ref, exposure);
                save(root / ("probe-off-" + name), off, exposure);
            }
            save(root / ("probe-on-" + name), on, exposure);
        };
        compareTerm("beauty", reference, baseline.lit, beauty, first, controlBeauty);
        Image ref{reference.width, reference.height, {}};
        ref.pixels.resize(visible.size());
        Image off = ref, on = ref, cold, control;
        if (!controlBeauty.pixels.empty()) control = ref;
        if (!first.pixels.empty()) cold = ref;
        for (const auto& term : terms) {
            const auto image = tracer.image(term.layer);
            compareTerm(term.name, image, term.off, term.on, term.cold, term.control);
            if (term.view == View::reflected_specular) {
                // On the common opaque mask, the first environment term is
                // exactly diffuse sky plus sky reflected by the receiver.
                const auto environment = tracer.image(Layer::environment);
                const auto diffuse     = tracer.image(Layer::diffuse_sky);
                Error sky, surfaces;
                auto residual = [](engine::Vec3 total, engine::Vec3 part) {
                    return engine::Vec3{std::max(0.f, total.x - part.x),
                                        std::max(0.f, total.y - part.y),
                                        std::max(0.f, total.z - part.z)};
                };
                for (size_t i = 0; i < visible.size(); ++i)
                    if (common(i)) {
                        const auto expected = residual(environment.pixels[i], diffuse.pixels[i]);
                        sky.add(expected, reflectedSky.pixels[i]);
                        surfaces.add(residual(image.pixels[i], expected),
                                     residual(term.on.pixels[i], reflectedSky.pixels[i]));
                    }
                save(root / "probe-on-reflected-sky", reflectedSky, exposure);
                std::ofstream out;
                out.exceptions(std::ios::failbit | std::ios::badbit);
                out.open(root / "probe-reflections.csv");
                out << std::setprecision(10)
                    << "layer,opaque_pixels,rmse_rgb,mae_rgb,max_abs,reference_luminance,vulkan_"
                       "luminance\n";
                sky.write(out, "sky");
                surfaces.write(out, "surfaces");
                out.close();
            }
            if (term.view == View::diffuse_sky && skyStart > 0) {
                const auto distant = tracer.image(Layer::distant_diffuse_sky);
                save(root / "probe-reference-distant-sky", distant, exposure);
                Error normal, skipped;
                for (size_t i = 0; i < visible.size(); ++i) {
                    if (!common(i)) continue;
                    normal.add(image.pixels[i], term.on.pixels[i]);
                    skipped.add(distant.pixels[i], term.on.pixels[i]);
                }
                std::ofstream out;
                out.exceptions(std::ios::failbit | std::ios::badbit);
                out.open(root / "probe-sky-distance.csv");
                out << std::setprecision(10)
                    << "start,opaque_pixels,reference_luminance,probe_luminance,mae_rgb,rmse_rgb\n";
                auto row = [&](float start, const Error& error) {
                    const double n = double(error.count);
                    out << start << ',' << error.count << ',' << error.ref / n << ','
                        << error.test / n << ',' << error.mae / (3 * n) << ','
                        << std::sqrt(error.sum / (3 * n)) << '\n';
                };
                row(0, normal);
                row(skyStart, skipped);
                out.close();
            }
            if (term.view == View::diffuse_bounce && !checkpoints.empty()) {
                std::ofstream out;
                out.exceptions(std::ios::failbit | std::ios::badbit);
                out.open(root / "feedback-convergence.csv");
                out << std::setprecision(10)
                    << "update,opaque_pixels,reference_luminance,control_luminance,feedback_"
                       "luminance,control_mae,feedback_mae\n";
                for (const auto& sample : checkpoints) {
                    Error a, b;
                    for (size_t i = 0; i < visible.size(); ++i)
                        if (common(i)) {
                            a.add(image.pixels[i], sample.control.pixels[i]);
                            b.add(image.pixels[i], sample.feedback.pixels[i]);
                        }
                    const double n = double(a.count);
                    out << sample.update << ',' << a.count << ',' << a.ref / n << ',' << a.test / n
                        << ',' << b.test / n << ',' << a.mae / (3 * n) << ',' << b.mae / (3 * n)
                        << '\n';
                }
                out.close();
            }
            if (term.view == View::direct || term.view == View::reflected_specular) continue;
            for (size_t i = 0; i < visible.size(); ++i) {
                ref.pixels[i] = ref.pixels[i] + image.pixels[i];
                off.pixels[i] = off.pixels[i] + term.off.pixels[i];
                on.pixels[i]  = on.pixels[i] + term.on.pixels[i];
                if (!cold.pixels.empty()) cold.pixels[i] = cold.pixels[i] + term.cold.pixels[i];
                if (!control.pixels.empty())
                    control.pixels[i] = control.pixels[i] + term.control.pixels[i];
            }
        }
        compareTerm("diffuse", ref, off, on, cold, control);
        if (!control.pixels.empty())
            save(root / "probe-error-control", difference(ref, control, true), exposure);
        if (!cold.pixels.empty())
            save(root / "probe-error-cold", difference(ref, cold, true), exposure);
        save(root / "probe-error-off", difference(ref, off, true), exposure);
        save(root / "probe-error-on", difference(ref, on, true), exposure);
        save(root / "probe-coverage", coverage, 1);
        double inside = 0, usable = 0, total = 0;
        for (size_t i = 0; i < visible.size(); ++i)
            if (common(i)) {
                inside += coverage.pixels[i].x;
                usable += coverage.pixels[i].y;
                ++total;
            }
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(root / "probe-comparison.csv");
        file << metrics.str();
        file.close();
        file.open(root / "probe-coverage.csv");
        file << std::setprecision(10)
             << "opaque_pixels,inside_fraction,visible_probe_fraction,blocked_fraction\n"
             << total << "," << inside / total << "," << usable / total << ","
             << (inside - usable) / total << "\n";
        file.close();
        std::cout << "Probe coverage on common opaque pixels " << inside / total << "  blocked "
                  << (inside - usable) / total << "\n"
                  << metrics.str();
    }
};
}  // namespace reference
