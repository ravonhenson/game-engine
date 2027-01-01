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
    float range, radius, sourceRadius;
    bool casts;
    Vec3 direction{};
    float inner{}, outer{};
    bool operator==(const Lamp&) const = default;
};

struct Surface {
    engine::Texture texture;
    Vec3 tint, emissive;
    float emission, tiling, metallic, roughness, normalScale, alpha, cutoff;
    engine::AlphaMode mode;
    bool unlit, colors, casts, faceNormal;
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
    std::shared_ptr<const JointBounds> joints;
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
float relative(Vec3 a, Vec3 b) {
    const float scale = std::max(peak(a), peak(b));
    return scale > 0 ? peak(a + b * -1.f) / scale : 0;
}
float relative(float a, float b) {
    const float scale = std::max(std::abs(a), std::abs(b));
    return scale > 0 ? std::abs(a - b) / scale : 0;
}
float separation(Vec3 a, Vec3 b) {
    const auto delta = a + b * -1.f;
    return std::sqrt(engine::dot(delta, delta));
}
// Bound the accumulated change over the effective averaging window to 8%
// of the signal or one degree. The chord of unit directions stays accurate
// for very small steps where acos(dot(a,b)) would round to zero.
float strength(float fraction, float angle = 0, float samples = 3) {
    return std::min(1.f, samples * std::max(fraction / .08f, angle / .017453293f));
}
float relevantTravel(float travel, float spacing, float budget) {
    return travel * engine::ProbeHistoryLength::limit > budget * spacing ? travel : 0;
}
bool lostSource(Vec3 from, Vec3 to) {
    // A dim channel fading through zero is not a whole-emitter removal.
    const auto drop = from + to * -1.f;
    return std::max({drop.x, drop.y, drop.z}) > .25f * peak(from);
}
Vec3 direction(Vec3 d) {
    return d * (1.f / std::sqrt(engine::dot(d, d)));
}
void lightRegion(engine::ProbeChanges& changes, const Lamp& lamp, Kind kind, float amount = 1,
                 float travel = 0) {
    if (lamp.range == 0) {
        changes.illumination(kind, amount, travel);
        return;
    }
    const Vec3 extent{lamp.range, lamp.range, lamp.range};
    changes.include({lamp.position + extent * -1.f, lamp.position + extent,
                     kind == Kind::lighting ? Kind::direct_light : kind, amount, travel});
}

ProbeChange bounds(const auto& item, const Mat4& model, Kind kind) {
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
        // Enclose the vertices influenced by each joint. A skinned point
        // lies inside their union's bounding box by convexity.
        auto transform = [&](uint32_t j) {
            return engine::affine::compose(item.model, matrices[j]);
        };
        if (!item.joints) return bounds(item, transform(0), kind);
        auto box = bounds(item.joints->front(), transform(item.joints->front().joint), kind);
        for (const auto& joint : std::span(*item.joints).subspan(1)) {
            const auto next = bounds(joint, transform(joint.joint), kind);
            box.low         = {std::min(box.low.x, next.low.x), std::min(box.low.y, next.low.y),
                               std::min(box.low.z, next.low.z)};
            box.high        = {std::max(box.high.x, next.high.x), std::max(box.high.y, next.high.y),
                               std::max(box.high.z, next.high.z)};
        }
        return box;
    }

    // Transform the bind box by the difference of the two transforms. This
    // bounds motion even when pure rotation leaves the world bounds unchanged.
    // For animation, estimate light change from the area-weighted RMS
    // of the individual bounds. A hand no longer moves a whole body.
    float displacement(const ProbeScene& old, const Subject& a, const Subject& b) const {
        auto motion = [&](const auto& shape, const Mat4& from, const Mat4& to) {
            Mat4 delta;
            for (size_t i = 0; i < delta.size(); ++i)
                delta[i] = to[i] - from[i];
            const auto box = bounds(shape, delta, Kind::moving_geometry);
            return std::max(peak(box.low), peak(box.high));
        };
        const auto before = old.palette(a), after = palette(b);
        if (before.empty()) return motion(a, a.model, b.model);
        auto jointTravel = [&](const auto& shape, uint32_t i) {
            return motion(shape, engine::affine::compose(a.model, before[i]),
                          engine::affine::compose(b.model, after[i]));
        };
        if (!a.joints) return jointTravel(a, 0);
        float meanSquare = 0;
        for (const auto& joint : *a.joints) {
            float travel = jointTravel(joint, joint.joint);
            meanSquare += joint.share * travel * travel;
        }
        return std::sqrt(meanSquare);
    }

    void detect(const ProbeScene& old, engine::ProbeChanges& changes, float spacing) const {
        if (sky != old.sky) {
            const float gain = relative(sky, old.sky);
            if (gain > .25f)
                changes.everywhere(Kind::lighting);
            else
                changes.everywhere(Kind::moving_light, strength(gain));
        }
        if (radiance != old.radiance ||
            (radiance != Vec3{} && (sun != old.sun || shadows != old.shadows))) {
            // At dawn, a step from black to a faint sun is a 100% relative
            // change in that source. Account for the remaining skylight.
            // A sun-only scene still responds immediately to switching off.
            const float was = peak(old.radiance), now = peak(radiance);
            const float scale = std::max({was, now, old.sky, sky});
            const float gain  = peak(radiance + old.radiance * -1.f) / scale;
            const float angle = separation(sun, old.sun) * (std::min(was, now) / scale);
            const bool hard   = shadows != old.shadows || gain > .25f || angle > .25f;
            changes.illumination(hard ? Kind::lighting : Kind::moving_light,
                                 hard ? 1 : strength(gain, angle));
        }
        difference(
            old.lamps, lamps,
            [&](const Lamp& a, const Lamp& b) {
                if (a == b) return;
                const float gain = std::max(
                    {relative(a.intensity, b.intensity), relative(a.range, b.range),
                     relative(a.radius, b.radius), relative(a.sourceRadius, b.sourceRadius),
                     a.casts == b.casts ? 0.f : 1.f});
                const float angle =
                    std::max({separation(a.direction, b.direction), std::abs(a.outer - b.outer),
                              std::abs(a.inner - b.inner)});
                const float distance = separation(a.position, b.position);
                const bool hard      = gain > .25f || angle > .25f || distance > 2 * spacing;
                const auto kind      = hard ? Kind::lighting : Kind::moving_light;
                const float amount   = hard ? 1 : strength(gain, angle);
                const float travel =
                    hard ? 0 : relevantTravel(distance, spacing, engine::ProbeChanges::light_cells);
                lightRegion(changes, a, kind, amount, travel);
                if (a.position != b.position || a.range != b.range)
                    lightRegion(changes, b, kind, amount, travel);
            },
            [&](const Lamp& lamp, bool) { lightRegion(changes, lamp, Kind::lighting); });

        difference(
            old.objects, objects,
            [&](const Subject& a, const Subject& b) {
                const bool edited = b.reset || a.mesh != b.mesh || a.revision != b.revision ||
                                    !a.surface.sameCoverage(b.surface) ||
                                    old.palette(a).size() != palette(b).size();
                const bool moved =
                    edited || a.model != b.model || !std::ranges::equal(old.palette(a), palette(b));
                const auto& from = a.surface;
                const auto& to   = b.surface;
                if (!moved && from == to) return;
                const bool removal = lostSource(from.emissive, to.emissive) ||
                                     lostSource(from.tint * from.emission, to.tint * to.emission) ||
                                     from.texture != to.texture || from.unlit != to.unlit ||
                                     from.casts != to.casts;
                const bool hard = edited || removal ||
                                  peak(engine::affine::origin(a.model) +
                                       engine::affine::origin(b.model) * -1.f) > 2 * spacing;
                if (moved && hard) {
                    changes.include(old.region(a, Kind::geometry));
                    changes.include(region(b, Kind::geometry));
                    return;
                }
                if (moved) {
                    const float travel = relevantTravel(displacement(old, a, b), spacing,
                                                        engine::ProbeChanges::distance_cells);
                    if (travel > 0) {
                        auto before     = old.region(a, Kind::moving_geometry);
                        auto after      = region(b, Kind::moving_geometry);
                        before.strength = after.strength = 0;
                        before.displacement = after.displacement = travel;
                        changes.include(before);
                        changes.include(after);
                    }
                }
                if (from != to) {
                    auto box = region(b, removal ? Kind::lighting : Kind::shading);
                    if (!removal && from.colors == to.colors && from.faceNormal == to.faceNormal) {
                        const float gain = std::max(
                            {relative(from.tint, to.tint), relative(from.emissive, to.emissive),
                             relative(from.emission, to.emission), relative(from.tiling, to.tiling),
                             std::abs(from.metallic - to.metallic),
                             std::abs(from.roughness - to.roughness),
                             std::abs(from.normalScale - to.normalScale)});
                        box.strength = strength(gain, 0, 2);
                    }
                    changes.include(box);
                }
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
            scene.lamps.push_back({key(type, l.light_id.value, i), l.position, l.intensity, l.range,
                                   l.radius, l.source_radius, l.cast_shadows});
    };
    point(primary, 0, 0);
    for (size_t i = 0; i < lighting.points.size(); ++i)
        point(lighting.points[i], 1, i);
    for (size_t i = 0; i < lighting.spots.size(); ++i) {
        const auto& s = lighting.spots[i];
        if (s.intensity != Vec3{})
            scene.lamps.push_back({key(2, s.light_id.value, i), s.position, s.intensity, s.range,
                                   s.radius, s.source_radius, s.cast_shadows,
                                   direction(s.direction), s.inner_angle, s.outer_angle});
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
        const Surface surface{
            m.texture,    m.tint,      m.emissive,      m.emission,        m.tiling,
            m.metallic,   m.roughness, m.normal_scale,  m.alpha.factor,    m.alpha.cutoff,
            m.alpha.mode, m.unlit,     m.vertex_colors, draw.cast_shadows, draw.ray_face_normal};
        scene.objects.push_back({key(0, surfaces_[index].object, index), mesh.revision, draw.mesh,
                                 table.model, mesh.center, mesh.extent, surface, table.jointBase,
                                 reset, mesh.jointBounds});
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
    stats.global_change =
        changes.global().light < engine::ProbeHistoryLength::limit || changes.global_travel() > 0;
    return VK_SUCCESS;
}
}  // namespace gpu
