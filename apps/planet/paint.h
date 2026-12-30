#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>

#include "engine/planet.h"

// Colors shared by the map images and the 3D planet, in display (sRGB) values.
namespace planet_view {
using namespace engine::planet;

struct Color {
    double r{}, g{}, b{};
};
inline Color operator*(Color c, double k) {
    return {c.r * k, c.g * k, c.b * k};
}
inline Color blend(Color a, Color b, double t) {
    t = std::clamp(t, 0., 1.);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}
inline Color ramp(std::span<const std::pair<double, Color>> stops, double v) {
    if (v <= stops.front().first) return stops.front().second;
    for (std::size_t i = 1; i < stops.size(); ++i)
        if (v < stops[i].first)
            return blend(stops[i - 1].second, stops[i].second,
                         (v - stops[i - 1].first) / (stops[i].first - stops[i - 1].first));
    return stops.back().second;
}

enum class Layer { world, height, rain, rivers, plates };
inline constexpr const char* biome_names[] = {"Ocean",  "Sea ice", "Lake",      "Ice",
                                              "Tundra", "Boreal",  "Grass",     "Forest",
                                              "Desert", "Savanna", "Rainforest"};
static_assert(std::size(biome_names) == std::size_t(Biome::count));

struct Paint {
    const Planet& planet;
    const Grid& grid;

    Color color(Layer layer, std::int32_t i) const {
        switch (layer) {
            case Layer::height: return height(i);
            case Layer::rain: return rain(i);
            case Layer::rivers: return rivers(i);
            case Layer::plates: return plates(i);
            default: return world(i);
        }
    }
    // Slope of the land or water surface, uphill, in meters per meter.
    Direction gradient(std::int32_t i) const {
        const auto p = grid.cells[i];
        Direction g{};
        for (auto j : grid.neighbors[i]) {
            if (j < 0) continue;
            const auto q = grid.cells[j];
            const Direction d{q.x - p.x, q.y - p.y, q.z - p.z};
            const double k = (planet.water[j] - planet.water[i]) /
                             (3 * (d.x * d.x + d.y * d.y + d.z * d.z) * planet.settings.radius);
            g.x += d.x * k, g.y += d.y * k, g.z += d.z * k;
        }
        return g;
    }
    bool wet(std::int32_t i) const { return planet.sea(i) || planet.biome[i] == Biome::lake; }
    bool river(std::int32_t i) const {
        return !planet.sea(i) && planet.biome[i] != Biome::lake && planet.flow[i] > river_flow;
    }

    Color biome(std::int32_t i) const {
        static constexpr Color colors[] = {{.03, .2, .42},  {.8, .9, .96},  {.16, .5, .72},
                                           {.95, .98, 1.},  {.6, .66, .56}, {.13, .36, .27},
                                           {.62, .72, .27}, {.23, .53, .2}, {.93, .77, .44},
                                           {.77, .69, .25}, {.05, .42, .16}};
        static_assert(std::size(colors) == std::size_t(Biome::count));
        const auto b = planet.biome[i];
        if (b == Biome::ocean)
            return blend({.1, .56, .68}, {.02, .14, .34}, std::sqrt(-planet.height[i] / 2300.));
        if (b != Biome::lake && b != Biome::ice && planet.height[i] > 900)
            return blend(colors[int(b)], {.47, .45, .43}, (planet.height[i] - 900) / 250.);
        return colors[int(b)];
    }
    Color world(std::int32_t i) const { return river(i) ? Color{.12, .45, .75} : biome(i); }
    Color height(std::int32_t i) const {
        static constexpr std::pair<double, Color> stops[] = {
            {-3500, {.02, .05, .2}}, {-1500, {.05, .2, .45}}, {-1, {.45, .75, .85}},
            {0, {.2, .45, .2}},      {250, {.55, .68, .3}},   {700, {.8, .68, .4}},
            {1300, {.55, .38, .28}}, {2000, {1, 1, 1}}};
        return ramp(stops, planet.sea(i) ? std::min(-1.f, planet.height[i]) : planet.height[i]);
    }
    Color rain(std::int32_t i) const {
        static constexpr std::pair<double, Color> stops[] = {{0, {.92, .8, .5}},
                                                             {260, {.85, .85, .5}},
                                                             {1000, {.3, .7, .45}},
                                                             {2000, {.1, .45, .7}},
                                                             {4000, {.2, .1, .5}}};
        const auto c                                      = ramp(stops, planet.rain[i]);
        return planet.sea(i) ? blend(c, {.6, .65, .7}, .75) : c;
    }
    Color rivers(std::int32_t i) const {
        if (planet.sea(i)) return {.1, .22, .35};
        if (planet.biome[i] == Biome::lake) return {.2, .85, .95};
        return blend({.13, .13, .12}, {.35, .8, 1}, std::log10(1 + planet.flow[i]) / 3.);
    }
    Color plates(std::int32_t i) const {
        const double hue = planet.plate[i] * .618034;
        auto wave        = [&](double shift) {
            return .55 + .3 * std::cos(2 * std::numbers::pi * (hue + shift));
        };
        const Color c{wave(0), wave(.33), wave(.67)};
        for (auto j : grid.neighbors[i])
            if (j >= 0 && planet.plate[j] != planet.plate[i]) return {.05, .05, .05};
        return planet.sea(i) ? c * .55 : c;
    }
};
}  // namespace planet_view
