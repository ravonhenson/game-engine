#include <algorithm>
#include <limits>

#include "probe_ray_scene.h"

namespace {
using namespace test;
int plane() {
    Scene scene;
    auto& face                = add(scene, -1.25f, 5);
    face.object_id            = {0xf0123456};
    face.material.material_id = {0xe0102030};
    face.ray_mask             = 0x80;
    PathTracer renderer(scene, 2);
    const auto settings = raySettings();
    renderer.render({}, dark(), center(), 1);
    const auto film = renderer.image();
    auto rays       = renderer.trace_probe_rays(settings);
    CHECK(rays.size() == settings.grid.size() * 64);
    for (uint32_t index = 0; index < settings.grid.size(); ++index) {
        auto origin     = settings.grid.center(index);
        auto directions = probe_directions(settings, index);
        unsigned count  = 0;
        for (uint32_t i = 0; i < 64; ++i) {
            const auto d = directions[i];
            CHECK(close(dot(d, d), 1));
            const float t   = (-1.25f - origin.z) / d.z;
            const auto p    = origin + d * t;
            const auto& hit = rays[index * 64 + i];
            const bool expected =
                t > 0 && t < settings.max_distance && std::abs(p.x) < 5 && std::abs(p.y) < 5;
            CHECK(hit.hit() == expected);
            if (!expected) {
                CHECK(hit == ProbeRayHit{});
                continue;
            }
            ++count;
            CHECK(close(t, hit.distance));
            CHECK(close(hit.normal, {0, 0, 1}) && hit.front_face && hit.mask == 0x80);
            CHECK(hit.object_id == face.object_id && hit.material_id == face.material.material_id);
            CHECK(hit.draw_index == 0 && hit.primitive < 2);
            const auto& mesh = scene.meshes[0];
            auto vertex      = [&](unsigned k) {
                const auto* q = mesh.vertices[mesh.indices[3 * hit.primitive + k]].position;
                return Vec3{q[0], q[1], q[2]} * 5;
            };
            const auto point = vertex(0) * (1 - hit.u - hit.v) + vertex(1) * hit.u +
                               vertex(2) * hit.v + face.position;
            CHECK(close(point, p));
        }
        CHECK(count > 15 && count < 40);
    }
    std::vector<Vec3> replay;
    for (uint32_t index = 0; index < settings.grid.size(); ++index) {
        const auto directions = probe_directions(settings, index);
        replay.insert(replay.end(), directions.begin(), directions.end());
    }
    CHECK(renderer.trace_probe_rays(settings, replay) == rays);
    std::ranges::fill(replay, Vec3{0, 0, 1});
    CHECK(std::ranges::none_of(renderer.trace_probe_rays(settings, replay), &ProbeRayHit::hit));
    replay.back() = {0, 0, -2};
    CHECK(rejects([&] { renderer.trace_probe_rays(settings, replay); }));
    replay.back().z = std::numeric_limits<float>::quiet_NaN();
    CHECK(rejects([&] { renderer.trace_probe_rays(settings, replay); }));
    replay.pop_back();
    CHECK(rejects([&] { renderer.trace_probe_rays(settings, replay); }));
    CHECK(renderer.stats().samples == 1 && renderer.image().pixels == film.pixels);
    auto changed         = settings;
    changed.max_distance = .01f;
    CHECK(std::ranges::none_of(renderer.trace_probe_rays(changed), &ProbeRayHit::hit));
    changed      = settings;
    changed.mask = 0x7f;
    CHECK(std::ranges::none_of(renderer.trace_probe_rays(changed), &ProbeRayHit::hit));
    changed = settings;
    ++changed.pass;
    CHECK(renderer.trace_probe_rays(changed) != rays);
    changed.max_distance = std::numeric_limits<float>::infinity();
    CHECK(rejects([&] { renderer.trace_probe_rays(changed); }));
    changed                = settings;
    changed.grid.counts[0] = 1;
    CHECK(rejects([&] { renderer.trace_probe_rays(changed); }));
    return 0;
}

int surfaces() {
    const auto scene = rayScene();
    const auto s     = raySettings();
    PathTracer renderer(scene, 4);
    auto hits = renderer.trace_probe_rays(s);
    CHECK(hits == PathTracer(scene, 1).trace_probe_rays(s));
    unsigned counts[4]{};
    for (auto& h : hits) {
        if (!h.hit()) continue;
        CHECK(h.draw_index < 3 && h.mask == (1u << h.draw_index));
        CHECK(h.material_id.value == 200 + h.draw_index && h.object_id.value == 100 + h.draw_index);
        CHECK(h.draw_index == 2 || (h.primitive == 1 || h.primitive == 2));
        ++counts[h.draw_index];
    }
    CHECK(counts[0] > 100 && counts[1] > 100 && counts[2] > 100 && !counts[3]);
    auto open          = s;
    open.mask          = 2;
    const auto through = renderer.trace_probe_rays(open);
    CHECK(std::ranges::count_if(through, &ProbeRayHit::hit) > counts[1]);
    for (const auto& h : through)
        CHECK(!h.hit() || h.draw_index == 1);
    return 0;
}
}  // namespace
int main() {
    return plane() || surfaces();
}
