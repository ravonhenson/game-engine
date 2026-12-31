#include "integrator.h"

namespace engine::trace::detail {
namespace {
// Keep the fixed survey, tie order and cell units in sync with probe_place.comp.
// Opposite pairs give a lone sheet at most half the backface votes.
constexpr float r = .57735026919f;
constexpr std::array<Vec3, 14> axes{{{1, 0, 0},
                                     {-1, 0, 0},
                                     {0, 1, 0},
                                     {0, -1, 0},
                                     {0, 0, 1},
                                     {0, 0, -1},
                                     {r, r, r},
                                     {-r, -r, -r},
                                     {r, r, -r},
                                     {-r, -r, r},
                                     {r, -r, r},
                                     {-r, r, -r},
                                     {-r, r, r},
                                     {r, -r, -r}}};
constexpr float epsilon = .0001f;

struct Contact {
    Vec3 normal{};
    float distance = -1;
};
using Survey = std::array<Contact, axes.size()>;
struct Inspector {
    const World& world;
    float spacing;
    ProbeQuery query;

    Contact trace(Vec3 point, Vec3 dir, float limit) const {
        Sampler rng{};
        Hit hit;
        if (!world.intersect({point, dir}, limit, rng, hit, Query::placement, nullptr, &query))
            return {};
        const auto& obj = *hit.object;
        const auto& t   = obj.mesh->triangles[hit.triangle];
        const auto n =
            unit(cross(affine::vector(obj.world, t.b - t.a), affine::vector(obj.world, t.c - t.a)));
        return {n * obj.handedness, hit.bary.t / spacing};
    }
    Survey survey(Vec3 point) const {
        Survey hits;
        for (size_t i = 0; i < axes.size(); ++i) {
            // Include contacts on the grid plane even with zero-distance rounding.
            auto& hit = hits[i];
            hit       = trace(point - axes[i] * (epsilon * spacing), axes[i], infinity);
            if (hit.distance >= 0) hit.distance = std::max(0.f, hit.distance - epsilon);
        }
        return hits;
    }
};

int backFaces(const Survey& hits) {
    int backs = 0;
    for (size_t i = 0; i < hits.size(); ++i)
        if (hits[i].distance >= 0 && dot(axes[i], hits[i].normal) > 0) ++backs;
    return backs;
}

Vec3 snap(Vec3 p) {
    auto quantize = [](float x) { return std::round(x * 1024.f) / 1024.f; };
    return {quantize(p.x), quantize(p.y), quantize(p.z)};
}
}  // namespace

ProbePlacement placeProbe(const World& world, Vec3 center, float spacing, uint8_t mask) {
    constexpr ProbePlacement inactive{{}, ProbeState::inactive};
    const Inspector inspector{world, spacing, {0, mask}};
    const auto hits = inspector.survey(center);
    // Require two opposing pairs before moving through a solid. Nine votes
    // still allow five depth ties at a block resting on a floor.
    const bool solid = backFaces(hits) >= 9;
    // Keep probes in free space where they are, except for contact within
    // about one quantization step. A full exit offset on free probes can
    // carry them out of shelter on a coarse grid.
    const float clearance = solid ? .08f : .001f;
    const float target    = solid ? .12f : .005f;
    Vec3 move{};
    float exit = 0;
    if (solid) {
        // Cross only the nearest reachable back face. Keep enough space
        // between the new origin and the surface even on oblique exits.
        float best = ProbePlacement::max_offset;
        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& h      = hits[i];
            const float cosine = dot(axes[i], h.normal);
            if (h.distance < 0 || cosine <= 0) continue;
            const float d = h.distance + target / cosine;
            if (d < best - epsilon) {
                best = d;
                move = axes[i] * d;
                exit = h.distance;
            }
        }
        if (move == Vec3{}) return inactive;
    } else {
        // A near surface pushes away on the current side. Combine contacts
        // so an edge or corner can clear more than one plane at a time.
        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& h = hits[i];
            if (h.distance < 0 || h.distance >= clearance) continue;
            const float cosine = dot(axes[i], h.normal);
            const Vec3 n       = cosine > 0 && h.distance > epsilon ? -h.normal : h.normal;
            move += n * std::max(0.f, target - std::abs(cosine) * h.distance - dot(n, move));
        }
        if (move == Vec3{}) return {};
    }
    move = snap(move);
    const ProbePlacement candidate{move, ProbeState::relocated};
    if (!candidate.well_formed()) return inactive;
    const auto dest = center + move * spacing;
    // Sweep back as far as the exit to catch a second thin wall crossed in transit.
    const float travel = length(move);
    const float limit  = travel - exit - epsilon;
    if (limit <= 0 || inspector.trace(dest, -move / travel, limit * spacing).distance >= 0)
        return inactive;
    const auto check = inspector.survey(dest);
    // At the destination require at least half the directions to be clear
    // of back faces. A first exit can still be inside an overlapping shell.
    if (backFaces(check) > 7) return inactive;
    for (const auto& h : check)
        if (h.distance >= 0 && h.distance < clearance) return inactive;
    return candidate;
}
}  // namespace engine::trace::detail
