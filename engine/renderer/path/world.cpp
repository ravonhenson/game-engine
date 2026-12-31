#include "world.h"
namespace engine::trace::detail {
MeshData::MeshData(assets::Geometry&& data, Stats& stats) : geometry(std::move(data)) {
    const auto& idx      = geometry.indices;
    const auto& vertices = geometry.vertices;
    require(!idx.empty() && idx.size() % 3 == 0 && idx.size() <= UINT32_MAX,
            "Expected a nonempty triangle list");
    for (const auto& v : vertices) {
        require(finite(vec(v.position)) && finite(vec(v.normal)) && finite(vec(v.tangent)) &&
                    std::isfinite(v.tangent[3]) && std::isfinite(v.uv[0]) && std::isfinite(v.uv[1]),
                "Non-finite vertex attribute");
    }
    auto position = [&](uint32_t i) {
        require(i < vertices.size(), "Vertex index out of range");
        return vec(vertices[i].position);
    };
    std::vector<Bounds> boxes;
    std::vector<uint32_t> active;
    boxes.reserve(idx.size() / 3);
    active.reserve(idx.size() / 3);
    for (size_t i = 0; i < idx.size(); i += 3) {
        const auto a = position(idx[i]), b = position(idx[i + 1]), c = position(idx[i + 2]);
        if (!(length2(cross(b - a, c - a)) > 1.e-30f)) {
            ++stats.skipped_degenerate;
            continue;
        }
        boxes.push_back({low(a, low(b, c)), high(a, high(b, c))});
        active.push_back(uint32_t(i));
    }
    const auto order = hierarchy.build(boxes);
    triangles.reserve(order.size());
    for (auto src : order) {
        const uint32_t first = active[src];
        triangles.push_back(
            {position(idx[first]), position(idx[first + 1]), position(idx[first + 2]), first});
    }
    stats.unique_triangles += triangles.size();
    stats.nodes += hierarchy.nodes.size();
}

bool World::intersect(const Ray& ray, float distance, Sampler& rng, Hit& hit, Query query,
                      const Hit* target, const ProbeQuery* probe) const {
    hit = {};
    top.traverse(ray, distance, [&](uint32_t start, uint32_t count) {
        for (uint32_t i = start; i < start + count; ++i) {
            const auto& obj = instances[i];
            if (probe && !(probe->mask & obj.ray_mask)) continue;
            // A probabilistic alpha blend cannot define a stable solid boundary.
            if (query == Query::placement && obj.material.alpha.mode == AlphaMode::blend) continue;
            if ((query == Query::deltaShadow || query == Query::fromLight) && !obj.casts) continue;
            // Leave the local direction unnormalized. t remains world distance
            // through nonuniform scale, reflection and shear.
            const Ray local{affine::point(obj.inverse, ray.origin),
                            affine::vector(obj.inverse, ray.direction), ray.tmin};
            const auto& mesh = *obj.mesh;
            const Projection project(local);
            auto triangles = [&](uint32_t base, uint32_t size) {
                for (uint32_t j = base; j < base + size; ++j) {
                    if (target && target->object == &obj && target->triangle == j) continue;
                    Bary bary;
                    if (!project.hit(mesh.triangles[j], local.tmin, distance, bary)) continue;
                    const Hit candidate{&obj, j, bary};
                    if (obj.material.alpha.mode != AlphaMode::opaque) {
                        const float a = coverage(candidate);
                        if (a <= 0) continue;
                        if (a < 1) {
                            const float xi =
                                probe
                                    ? uniform(scramble(probe->key ^ scramble(obj.draw_index) ^
                                                       (mesh.triangles[j].first / 3 * 0x85ebca6bu)))
                                    : rng.next();
                            if (xi >= a) continue;
                        }
                    }
                    hit      = candidate;
                    distance = bary.t;
                    if (query == Query::visibility || query == Query::deltaShadow) return true;
                }
                return false;
            };
            if (mesh.hierarchy.traverse(local, distance, triangles)) return true;
        }
        return false;
    });
    return hit.object != nullptr;
}

float World::emitterPdf(const Hit& hit, float distance2, Vec3 wi) const {
    if (hit.object->emitter == none) return 0;
    const uint32_t id  = hit.object->emitter + hit.triangle;
    const auto& m      = hit.object->world;
    const auto& t      = hit.object->mesh->triangles[hit.triangle];
    const auto normal  = unit(cross(affine::vector(m, t.b - t.a), affine::vector(m, t.c - t.a)));
    const float cosine = std::abs(dot(normal, wi));
    return cosine > 0 ? lights.probability(id) * distance2 / (emitters[id].area * cosine) : 0;
}
}  // namespace engine::trace::detail
