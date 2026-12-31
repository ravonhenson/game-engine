#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "engine/affine.h"
#include "vulkan/ray_queries.h"

namespace gpu {
namespace {
using engine::Mat4;
using engine::ProbeChange;
using engine::Vec3;
using Kind = ProbeChange::Kind;

struct Lamp {
    uint64_t key;
    Vec3 position, intensity;
    float range, radius;
    Vec3 direction{};
    float inner{}, outer{};
    bool operator==(const Lamp&) const = default;
};

struct Surface {
    engine::Texture texture;
    Vec3 tint, emissive;
    float emission, tiling, metallic, roughness, normalScale, alpha, cutoff;
    engine::AlphaMode mode;
    bool unlit, colors, casts;
    bool operator==(const Surface&) const = default;
    bool sameCoverage(const Surface& other) const {
        return mode == other.mode &&
               (mode == engine::AlphaMode::opaque ||
                (alpha == other.alpha && cutoff == other.cutoff && texture == other.texture &&
                 colors == other.colors && tiling == other.tiling));
    }
};

struct Subject {
    uint64_t key, revision;
    engine::Mesh mesh;
    Mat4 model;
    Vec3 center, extent;
    Surface surface;
    uint32_t jointBase;
    bool reset;
};

// IDs survive reordering. Fall back to the submitted ordinal for anonymous
// entries. The key space also distinguishes the primary light and spot cones.
uint64_t key(uint32_t type, uint32_t id, size_t ordinal) {
    return (uint64_t(type) << 33u) | (id ? uint64_t(id) : ((uint64_t{1} << 32u) | ordinal));
}

template <class T>
void order(std::vector<T>& items) {
    if (!std::ranges::is_sorted(items, {}, &T::key)) std::ranges::stable_sort(items, {}, &T::key);
}
template <class T, class Compare, class Changed>
void difference(const std::vector<T>& old, const std::vector<T>& now, Compare compare,
                Changed changed) {
    auto a = old.begin(), b = now.begin();
    while (a != old.end() && b != now.end()) {
        if (a->key < b->key)
            changed(*a++, true);
        else if (b->key < a->key)
            changed(*b++, false);
        else
            compare(*a++, *b++);
    }
    while (a != old.end())
        changed(*a++, true);
    while (b != now.end())
        changed(*b++, false);
}

float peak(Vec3 a) {
    return std::max({std::abs(a.x), std::abs(a.y), std::abs(a.z)});
}
bool jump(Vec3 a, Vec3 b) {
    return peak(a + b * -1.f) > .25f * std::max(peak(a), peak(b));
}
bool jump(float a, float b) {
    return std::abs(a - b) > .25f * std::max(a, b);
}
bool lostSource(Vec3 from, Vec3 to) {
    return from.x * .75f > to.x || from.y * .75f > to.y || from.z * .75f > to.z;
}
Vec3 direction(Vec3 d) {
    return d * (1.f / std::sqrt(engine::dot(d, d)));
}
void lightRegion(engine::ProbeChanges& changes, const Lamp& lamp, Kind kind) {
    if (lamp.range == 0) {
        changes.everywhere(kind);
        return;
    }
    const Vec3 extent{lamp.range, lamp.range, lamp.range};
    changes.include({lamp.position + extent * -1.f, lamp.position + extent, kind});
}

ProbeChange bounds(const Subject& item, const Mat4& model, Kind kind) {
    const auto center = engine::affine::point(model, item.center);
    auto extent       = [&](size_t axis) {
        return std::abs(model[axis]) * item.extent.x + std::abs(model[axis + 4]) * item.extent.y +
               std::abs(model[axis + 8]) * item.extent.z;
    };
    const Vec3 half{extent(0), extent(1), extent(2)};
    return {center + half * -1.f, center + half, kind};
}
}  // namespace

// Only the accepted snapshot is compared. Keep its bounds, transforms, pose
// matrices and material inputs by value so edits and eviction cannot mutate it.
struct ProbeScene {
    Vec3 sun, radiance;
    float sky;
    uint32_t joints;
    bool shadows;
    std::vector<Lamp> lamps;
    std::vector<Subject> objects;
    std::vector<Mat4> poses;

    size_t bytes() const {
        return sizeof(*this) + lamps.capacity() * sizeof(Lamp) +
               objects.capacity() * sizeof(Subject) + poses.capacity() * sizeof(Mat4);
    }
    std::span<const Mat4> palette(const Subject& item) const {
        if (item.jointBase == UINT32_MAX) return {};
        return std::span<const Mat4>(poses).subspan(item.jointBase, joints);
    }
    ProbeChange region(const Subject& item, Kind kind) const {
        const auto matrices = palette(item);
        if (matrices.empty()) return bounds(item, item.model, kind);
        // A skin is a convex combination of joint transforms. Enclose all of
        // them even when a joint moves beyond the original bind-pose box.
        auto box = bounds(item, engine::affine::compose(item.model, matrices.front()), kind);
        for (const auto& m : matrices.subspan(1)) {
            const auto next = bounds(item, engine::affine::compose(item.model, m), kind);
            box.low         = {std::min(box.low.x, next.low.x), std::min(box.low.y, next.low.y),
                               std::min(box.low.z, next.low.z)};
            box.high        = {std::max(box.high.x, next.high.x), std::max(box.high.y, next.high.y),
                               std::max(box.high.z, next.high.z)};
        }
        return box;
    }

    void detect(const ProbeScene& old, engine::ProbeChanges& changes, float spacing) const {
        const bool shadowChange = shadows != old.shadows && radiance != Vec3{};
        if (shadowChange || radiance != old.radiance || sky != old.sky ||
            (sun != old.sun && radiance != Vec3{})) {
            const bool hard = shadowChange || jump(radiance, old.radiance) || jump(sky, old.sky) ||
                              (radiance != Vec3{} && jump(sun, old.sun));
            changes.everywhere(hard ? Kind::lighting : Kind::moving_light);
        }
        difference(
            old.lamps, lamps,
            [&](const Lamp& a, const Lamp& b) {
                if (a == b) return;
                const bool hard = jump(a.intensity, b.intensity) ||
                                  peak(a.position + b.position * -1.f) > 2 * spacing ||
                                  jump(a.range, b.range) || jump(a.radius, b.radius) ||
                                  jump(a.inner, b.inner) || jump(a.outer, b.outer) ||
                                  jump(a.direction, b.direction);
                const auto kind = hard ? Kind::lighting : Kind::moving_light;
                lightRegion(changes, a, kind);
                if (a.position != b.position || a.range != b.range) lightRegion(changes, b, kind);
            },
            [&](const Lamp& lamp, bool) { lightRegion(changes, lamp, Kind::lighting); });

        difference(
            old.objects, objects,
            [&](const Subject& a, const Subject& b) {
                const bool edited = b.reset || a.mesh != b.mesh || a.revision != b.revision ||
                                    !a.surface.sameCoverage(b.surface);
                const bool moved =
                    edited || a.model != b.model || !std::ranges::equal(old.palette(a), palette(b));
                if (!moved && a.surface == b.surface) return;
                const auto delta =
                    engine::affine::origin(a.model) + engine::affine::origin(b.model) * -1.f;
                const auto& from = a.surface;
                const auto& to   = b.surface;
                // A gradual fade should keep propagating light. Abrupt
                // losses, including tinted legacy emission, reject old energy.
                const bool removal = lostSource(from.emissive, to.emissive) ||
                                     lostSource(from.tint * from.emission, to.tint * to.emission) ||
                                     from.texture != to.texture || from.unlit != to.unlit ||
                                     from.casts != to.casts;
                const bool hard = edited || removal || peak(delta) > 2 * spacing;
                const auto kind = moved ? (hard ? Kind::geometry : Kind::moving_geometry)
                                        : (removal ? Kind::lighting : Kind::shading);
                if (moved) changes.include(old.region(a, kind));
                changes.include(region(b, kind));
            },
            [&](const Subject& item, bool removed) {
                changes.include((removed ? old : *this).region(item, Kind::geometry));
            });
    }
};

VkResult RayFrame::detectChanges(Resources& r, const engine::ProbeRayRequest& request,
                                 const ProbeHistory& history, engine::PointLight primary,
                                 const engine::Lighting& lighting,
                                 std::span<const engine::Draw> draws,
                                 const engine::InstanceScene& population) {
    changes = {};
    if (!stats.adaptive) {
        tracked_.reset();
        return VK_SUCCESS;
    }
    if (!tracked_) tracked_ = std::make_shared<ProbeScene>();
    auto& scene    = *tracked_;
    scene.sky      = lighting.environment;
    scene.shadows  = lighting.shadows;
    scene.sun      = direction(lighting.sun_direction);
    scene.radiance = lighting.sun_radiance;
    scene.lamps.clear();
    auto point = [&](const engine::PointLight& l, uint32_t type, size_t i) {
        if (l.intensity != Vec3{})
            scene.lamps.push_back(
                {key(type, l.light_id.value, i), l.position, l.intensity, l.range, l.radius});
    };
    point(primary, 0, 0);
    for (size_t i = 0; i < lighting.points.size(); ++i)
        point(lighting.points[i], 1, i);
    for (size_t i = 0; i < lighting.spots.size(); ++i) {
        const auto& s = lighting.spots[i];
        if (s.intensity != Vec3{})
            scene.lamps.push_back({key(2, s.light_id.value, i), s.position, s.intensity, s.range,
                                   s.radius, direction(s.direction), s.inner_angle, s.outer_angle});
    }
    order(scene.lamps);
    scene.objects.clear();
    scene.objects.reserve(stats.instances);
    scene.joints = population.joints;
    scene.poses.clear();
    if (stats.posed_meshes) scene.poses.assign(population.poses.begin(), population.poses.end());
    auto record = [&](const engine::Draw& draw, size_t index, bool reset) {
        if (!(draw.ray_mask & settings_.mask)) return;
        const auto& mesh  = r.mesh(draw.mesh);
        const auto& m     = draw.material;
        const auto& table = lightingTable_[index];
        const Surface surface{m.texture,       m.tint,           m.emissive,   m.emission,
                              m.tiling,        m.metallic,       m.roughness,  m.normal_scale,
                              m.alpha.factor,  m.alpha.cutoff,   m.alpha.mode, m.unlit,
                              m.vertex_colors, draw.cast_shadows};
        scene.objects.push_back({key(0, surfaces_[index].object, index), mesh.revision, draw.mesh,
                                 table.model, mesh.center, mesh.extent, surface, table.jointBase,
                                 reset});
    };
    for (size_t i = 0; i < draws.size(); ++i)
        record(draws[i], i, draws[i].motion.reset);
    std::unordered_set<uint32_t> resetIds;
    for (auto id : population.reset_motion)
        resetIds.insert(id.value);
    for (size_t i = 0; i < population.instances.size(); ++i) {
        const auto& actor = population.instances[i];
        const auto& draw  = population.models[actor.model].near_mesh;
        record(draw, i + draws.size(),
               draw.motion.reset || resetIds.contains(actor.object_id.value));
    }
    order(scene.objects);
    changes.adaptive = true;
    try {
        if (previous) scene.detect(*history.tracked, changes, settings_.grid.spacing);
        for (const auto& item : request.update->changes)
            changes.include(item);
    } catch (const std::invalid_argument&) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    stats.tracking_bytes = scene.bytes();
    stats.change_regions = uint32_t(changes.regions().size());
    stats.global_change  = changes.global().light < engine::ProbeHistoryLength::limit;
    return VK_SUCCESS;
}
}  // namespace gpu
