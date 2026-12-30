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

struct ProbeComparison {
    struct Term {
        const char* name;
        engine::LightingView view;
        engine::trace::Layer layer;
        Image off{}, on{};
    };
    using View  = engine::LightingView;
    using Layer = engine::trace::Layer;
    std::array<Term, 5> terms{{{"primary", View::direct, Layer::primary},
                               {"sky", View::diffuse_sky, Layer::diffuse_sky},
                               {"bounce", View::diffuse_bounce, Layer::diffuse_bounce},
                               {"emitters", View::diffuse_emitters, Layer::diffuse_emitters},
                               {"specular", View::reflected_specular, Layer::reflected_specular}}};
    Image beauty, coverage;

    void capture(Raster& renderer, engine::Lighting light,
                 std::shared_ptr<const engine::ProbeVolume> probes, const fs::path& root,
                 uint32_t frames) {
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
        light.probes = std::move(probes);
        for (auto& term : terms)
            term.on = renderer.sample(light, term.view);
        beauty   = renderer.sample(light, View::beauty);
        coverage = renderer.sample(light, View::probe_coverage);
        preview("on");
        if (frames) {
            renderer.time(light, frames, timings);
            timings.close();
        }
    }

    void compare(const fs::path& root, const engine::trace::PathTracer& tracer,
                 const Capture& baseline, const Image& reference, float exposure) const {
        const auto visible = tracer.coverage();
        std::ostringstream metrics;
        metrics << std::setprecision(9)
                << "layer,opaque_pixels,rmse_rgb,mae_rgb,max_abs,reference_luminance,vulkan_"
                   "luminance\n";
        auto common = [&](size_t i) { return visible[i] == 1 && baseline.coverage[i] > .999f; };
        auto compareTerm = [&](const std::string& name, const Image& ref, const Image& off,
                               const Image& on) {
            Error a, b;
            for (size_t i = 0; i < visible.size(); ++i)
                if (common(i)) {
                    a.add(ref.pixels[i], off.pixels[i]);
                    b.add(ref.pixels[i], on.pixels[i]);
                }
            a.write(metrics, (name + "_off").c_str());
            b.write(metrics, (name + "_on").c_str());
            if (name != "beauty") {
                save(root / ("probe-reference-" + name), ref, exposure);
                save(root / ("probe-off-" + name), off, exposure);
            }
            save(root / ("probe-on-" + name), on, exposure);
        };
        compareTerm("beauty", reference, baseline.lit, beauty);
        Image ref{reference.width, reference.height, {}};
        ref.pixels.resize(visible.size());
        Image off = ref, on = ref;
        for (const auto& term : terms) {
            const auto image = tracer.image(term.layer);
            compareTerm(term.name, image, term.off, term.on);
            if (term.view == View::direct || term.view == View::reflected_specular) continue;
            for (size_t i = 0; i < visible.size(); ++i) {
                ref.pixels[i] = ref.pixels[i] + image.pixels[i];
                off.pixels[i] = off.pixels[i] + term.off.pixels[i];
                on.pixels[i]  = on.pixels[i] + term.on.pixels[i];
            }
        }
        compareTerm("diffuse", ref, off, on);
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
