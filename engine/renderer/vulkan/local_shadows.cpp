#include "vulkan/local_shadows.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

#include "engine/affine.h"
#include "vulkan/check.h"

namespace gpu {
namespace {
using engine::dot;
using engine::Vec3;
using engine::affine::cross;

Vec3 unit(Vec3 v) {
    return v * (1.f / std::sqrt(dot(v, v)));
}
float norm(Vec3 v) {
    return std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
}
constexpr Vec3 axes[]   = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
constexpr float epsilon = 64.f * std::numeric_limits<float>::epsilon();

uint64_t identity(uint32_t type, uint32_t id, uint32_t ordinal) {
    // A missing ID has ordinal lifetime. In all cases verify the actual
    // projection as well, even for duplicate IDs in a borrowed light list.
    return (uint64_t(type) << 33) | (id ? uint64_t(id) : (uint64_t{1} << 32) | ordinal);
}
}  // namespace

bool LocalShadowFace::excludes(const engine::Mat4& m, Vec3 center, Vec3 extent) const {
    using namespace engine::affine;
    const auto delta = point(m, center) + origin * -1.f;
    const auto a = column(m, 0), b = column(m, 1), c = column(m, 2);
    float margin = epsilon * (norm(origin) + norm(engine::affine::origin(m)) +
                              norm(a) * (std::abs(center.x) + extent.x) +
                              norm(b) * (std::abs(center.y) + extent.y) +
                              norm(c) * (std::abs(center.z) + extent.z) + 1);
    auto outside = [&](Vec3 plane, float limit) {
        const float support = std::abs(dot(a, plane)) * extent.x +
                              std::abs(dot(b, plane)) * extent.y +
                              std::abs(dot(c, plane)) * extent.z;
        return dot(delta, plane) + support + margin * norm(plane) < limit;
    };
    const auto z = forward * tangent;
    return outside(forward, nearPlane) || (range > 0 && outside(forward * -1.f, -range)) ||
           outside(z + side, 0) || outside(z + side * -1.f, 0) || outside(z + up, 0) ||
           outside(z + up * -1.f, 0);
}

void LocalShadows::track(const Resources& r, const engine::Camera& eye,
                         std::span<const engine::Draw> draws, const engine::InstanceScene& scene) {
    // Invalidate against BOTH the old and new volume of each changed caster.
    // An edit outside a bounded light cannot affect any of its receivers.
    auto invalidate = [&](const Sphere& s) {
        for (auto& c : candidates_) {
            if (!c.reuse) continue;
            const auto d      = s.center + c.light.position * -1.f;
            const float reach = c.light.range + s.radius +
                                epsilon * (norm(s.center) + norm(c.light.position) + s.radius + 1);
            if (c.light.range <= 0 || !(dot(d, d) > reach * reach)) c.reuse = nullptr;
        }
    };
    auto& cur       = pending_;
    const auto& old = previous_;
    cur.poses.assign(scene.poses.begin(), scene.poses.end());
    cur.joints = scene.joints;
    poseChanged_.resize(cur.joints ? cur.poses.size() / cur.joints : 0);
    for (size_t i = 0; i < poseChanged_.size(); ++i) {
        const auto start = i * cur.joints;
        poseChanged_[i] =
            old.joints != cur.joints || start + cur.joints > old.poses.size() ||
            !std::equal(cur.poses.begin() + start, cur.poses.begin() + start + cur.joints,
                        old.poses.begin() + start);
    }
    cur.casters.reserve(draws.size() + scene.instances.size());
    auto append = [&](const engine::Draw& draw, const engine::Instance* actor) {
        if (!draw.cast_shadows) return;
        const auto transform = draw.matrix();
        auto handle          = draw.mesh;
        if (draw.lod) {
            const auto d =
                engine::affine::point(transform, r.mesh(handle).center) + eye.position * -1.f;
            if (dot(d, d) >= draw.lod->distance * draw.lod->distance) handle = draw.lod->mesh;
        }
        const auto& mesh = r.mesh(handle);
        Caster item{transform, handle, mesh.revision};
        if (draw.material.alpha.mode == engine::AlphaMode::mask) {
            item.texture  = draw.material.texture;
            item.tiling   = draw.material.tiling;
            item.coverage = r.material(draw.material, 0, actor != nullptr, false).flags;
        }
        if (actor) {
            const auto& model = scene.models[actor->model];
            item.position     = actor->position;
            item.scale        = actor->scale;
            item.yaw          = actor->yaw;
            if (cur.joints) item.pose = actor->pose;
            item.bound = {actor->position + Vec3{0, model.center_y * actor->scale, 0},
                          model.radius * actor->scale};
        } else {
            const auto a = engine::affine::column(transform, 0),
                       b = engine::affine::column(transform, 1),
                       c = engine::affine::column(transform, 2);
            const auto h = mesh.extent;
            item.bound   = {engine::affine::point(transform, mesh.center),
                            norm(a) * h.x + norm(b) * h.y + norm(c) * h.z};
        }
        const auto i = cur.casters.size();
        cur.casters.push_back(item);
        if (i < old.casters.size()) {
            if (item == old.casters[i] && (item.pose == UINT32_MAX || !poseChanged_[item.pose]))
                return;
            invalidate(old.casters[i].bound);
        }
        invalidate(item.bound);
    };
    for (const auto& d : draws)
        append(d, nullptr);
    for (const auto& a : scene.instances)
        append(scene.models[a.model].far_mesh, &a);
    for (auto i = cur.casters.size(); i < old.casters.size(); ++i)
        invalidate(old.casters[i].bound);
}

VkResult LocalShadows::prepare(Resources& r, const engine::Camera& eye, engine::PointLight primary,
                               const engine::Lighting& lighting,
                               std::span<const engine::Draw> draws,
                               const engine::InstanceScene& population) {
    const auto& options  = lighting.local_shadows;
    stats                = {};
    uniforms             = {};
    uniforms.settings[2] = float(options.samples);
    uniforms.primary[0]  = primary.source_radius;
    uniforms.primary[2]  = primary.cast_shadows ? 1.f : 0.f;
    pending_.atlas.reset();
    pending_.lights.clear();
    pending_.casters.clear();
    pending_.poses.clear();
    candidates_.clear();
    addresses_.clear();
    if (options.filter == engine::LocalShadowFilter::off) return VK_SUCCESS;
    const uint32_t points = uint32_t(lighting.points.size());
    const uint32_t locals = points + uint32_t(lighting.spots.size());
    auto add = [&](const auto& p, uint32_t type, uint32_t ordinal, uint32_t slot, Vec3 axis = {},
                   float tangent = 1.f) {
        if (!p.cast_shadows || p.intensity == Vec3{}) return;
        const auto delta = p.position + eye.position * -1.f;
        const auto power =
            std::max({std::abs(p.intensity.x), std::abs(p.intensity.y), std::abs(p.intensity.z)});
        const float score = power / std::max(.01f, dot(delta, delta));
        candidates_.push_back({{identity(type, p.light_id.value, ordinal), p.position, axis,
                                p.range, options.near_plane, tangent},
                               slot,
                               axis == Vec3{} ? 6u : 1u,
                               score});
    };
    add(primary, 0, 0, locals);
    for (uint32_t i = 0; i < points; ++i)
        add(lighting.points[i], 1, i, i);
    for (uint32_t i = 0; i < lighting.spots.size(); ++i) {
        const auto& spot = lighting.spots[i];
        // A projection degenerates at a 90-degree half-angle. Wide spots
        // use all six faces, with the cone still applied by the light shader.
        if (spot.outer_angle > 1.35f)
            add(spot, 2, i, points + i);
        else
            add(spot, 2, i, points + i, unit(spot.direction),
                std::max(.001f, std::tan(spot.outer_angle)));
    }
    if (candidates_.empty()) return VK_SUCCESS;
    stats.requested = uint32_t(candidates_.size());
    // Choose a bounded working set before looking up cached tiles. Ties
    // resolve by stable light identity, independently of cluster ordering.
    std::ranges::sort(candidates_, [](const auto& a, const auto& b) {
        if (a.importance != b.importance) return a.importance > b.importance;
        if (a.light.key != b.light.key) return a.light.key < b.light.key;
        return a.slot < b.slot;
    });
    uint32_t used = 0;
    size_t kept   = 0;
    for (const auto& c : candidates_) {
        if (used + c.count > LocalShadowUniforms::capacity) continue;
        used += c.count;
        candidates_[kept++] = c;
    }
    candidates_.resize(kept);
    const uint32_t side = 8 * options.tile_size;
    const auto& old     = previous_;
    if (old.atlas && old.atlas->extent.width == side)
        pending_.atlas = old.atlas;
    else {
        auto image = std::make_shared<Image>();
        VK_TRY(
            r.makeImage(*image, {side, side}, VK_FORMAT_D32_SFLOAT,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
        pending_.atlas = std::move(image);
    }
    stats.atlas_bytes = pending_.atlas->size;
    pending_.culled =
        lighting.cull_shadow_casters && lighting.geometry != engine::GeometryMode::reference;
    if (initialized() && pending_.culled == old.culled) {
        uint64_t taken = 0;
        for (auto& c : candidates_)
            for (size_t i = 0; i < old.lights.size(); ++i) {
                const auto bit = uint64_t{1} << i;
                if (!(taken & bit) && old.lights[i].light == c.light) {
                    c.reuse = &old.lights[i];
                    taken |= bit;
                    break;
                }
            }
    }
    track(r, eye, draws, population);
    // Logical faces are contiguous for the shaders. Physical tiles can be
    // scattered, so inserting a cube light never compacts a cached map.
    uint64_t free = UINT64_MAX;
    for (const auto& c : candidates_)
        if (c.reuse)
            for (uint32_t j = 0; j < c.count; ++j)
                free &= ~(uint64_t{1} << c.reuse->tiles[j]);
    uniforms.settings[0] = float(options.tile_size);
    uniforms.settings[1] = float(options.filter);
    uniforms.settings[3] = options.bias;
    addresses_.assign(locals, 0);
    uint32_t first = 0;
    for (const auto& c : candidates_) {
        if (!c.reuse && stats.updated >= options.max_updates) continue;
        auto& entry = pending_.lights.emplace_back(Entry{c.light});
        if (c.reuse)
            ++stats.reused;
        else
            ++stats.updated;
        const auto address = float(first + 1) * (c.count == 1 ? -1.f : 1.f);
        if (c.slot == locals)
            uniforms.primary[1] = address;
        else
            addresses_[c.slot] = address;
        for (uint32_t j = 0; j < c.count; ++j) {
            const auto tile = c.reuse ? c.reuse->tiles[j] : uint32_t(std::countr_zero(free));
            if (!c.reuse) {
                free &= free - 1;
                updates_[stats.faces++] = first + j;
            }
            entry.tiles[j] = tile;
            const auto z   = c.count == 1 ? c.light.axis : axes[j];
            const auto x   = unit(cross(std::abs(z.y) > .99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0}, z));
            uniforms.faces[first + j] = {c.light.position, c.light.nearPlane, x, c.light.tangent,
                                         cross(z, x),      float(tile),       z, c.light.range};
        }
        first += c.count;
    }
    // Never sample an invalid old projection while an update is deferred.
    stats.deferred = stats.requested - stats.reused - stats.updated;
    return VK_SUCCESS;
}

void LocalShadows::submitted() {
    std::swap(previous_, pending_);
    pending_.atlas.reset();
}
}  // namespace gpu
