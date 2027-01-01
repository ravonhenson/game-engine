#include "vulkan/temporal.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "engine/affine.h"

namespace gpu {
namespace {
using namespace engine;
constexpr uint32_t reactive = 1u << 31;
constexpr uint32_t missing  = UINT32_MAX;

// Center the first eight Halton(2,3) samples to avoid a directional bias.
constexpr float jitter[][2] = {{7.f / 128, -1.f / 6},   {-25.f / 128, 1.f / 6},
                               {39.f / 128, -7.f / 18}, {-41.f / 128, -1.f / 18},
                               {23.f / 128, 5.f / 18},  {-9.f / 128, -5.f / 18},
                               {55.f / 128, 1.f / 18},  {-49.f / 128, 7.f / 18}};

bool cameraCut(const Camera& a, const Camera& b) {
    const auto v         = a.position + b.position * -1.f;
    const float distance = .25f * std::min(a.farthest, b.farthest);
    return dot(camera_basis(a.yaw, a.pitch).forward, camera_basis(b.yaw, b.pitch).forward) < .6f ||
           dot(v, v) > distance * distance || a.focal_length > 2 * b.focal_length ||
           b.focal_length > 2 * a.focal_length;
}

// Bound the change in view depth at any point in either frustum. At
// depth z the longest corner ray is z * sqrt(1 + (1 + aspect^2) / f^2).
// With at most 3% drift, a 4% margin still protects the far clip plane.
bool smallDepthChange(const Camera& a, const Camera& b, float aspect) {
    const auto displacement = a.position + b.position * -1.f;
    const auto rotation =
        camera_basis(a.yaw, a.pitch).forward + camera_basis(b.yaw, b.pitch).forward * -1.f;
    const float focal = std::min(a.focal_length, b.focal_length);
    const float ray2  = 1 + (1 + aspect * aspect) / (focal * focal);
    const float bound =
        std::sqrt(dot(displacement, displacement)) +
        std::max(a.farthest, b.farthest) * std::sqrt(ray2 * dot(rotation, rotation)) +
        std::abs(a.farthest - b.farthest);
    return bound <= .03f * std::min(a.farthest, b.farthest);
}

// Tokens are local to one image. Zero is invalid and one means sky.
// Projecting a previous token rather than hashing IDs avoids collisions.
uint32_t token(size_t index) {
    return 2u * (uint32_t(index) + 1);
}
uint64_t key(const Draw& draw) {
    // Only a unique static mesh can match without an explicit object key.
    return draw.object_id ? draw.object_id.value : (1ull << 32) | draw.mesh.geometry_id.value;
}
uint32_t flag(const Draw& draw) {
    return draw.motion.reactive ? reactive : 0;
}
uint32_t bits(float f) {
    return std::bit_cast<uint32_t>(f);
}
}  // namespace

// Merge sorted IDs into a dense current-to-previous permutation. Sequential
// populations take a linear walk with no per-actor allocations. Reject zero
// and duplicates on either side, even when the input arrays have been sorted.
void MotionHistory::match(Index& current, const Index& previous) {
    if (!std::ranges::is_sorted(current)) std::ranges::sort(current);
    matches_.assign(current.size(), missing);
    size_t j = 0;
    for (size_t i = 0; i < current.size(); ++i) {
        const auto [id, slot] = current[i];
        if (!id || (i && current[i - 1].first == id) ||
            (i + 1 < current.size() && current[i + 1].first == id))
            continue;
        while (j < previous.size() && previous[j].first < id)
            ++j;
        if (j < previous.size() && previous[j].first == id &&
            (j + 1 == previous.size() || previous[j + 1].first != id))
            matches_[slot] = previous[j].second;
    }
}

MotionHistory::Surface::Surface(const Resources& r, const Draw& d, EffectId effectId)
    : transform(d.matrix()),
      geometry(d.mesh.geometry_id),
      texture(d.material.texture),
      material(r.material(d.material, d.material.effect.value_or(effectId).slot, false, true)),
      casts(d.cast_shadows) {
    const auto& mesh = r.mesh(d.mesh);
    revision         = mesh.revision;
    radiusSquared    = mesh.radiusSquared;
    if (d.lod) {
        alternate         = d.lod->mesh.geometry_id;
        alternateRevision = r.mesh(d.lod->mesh).revision;
    }
}

bool MotionHistory::Surface::matches(const Surface& p, const Motion& motion) const {
    // Validate the alpha test and translucent coverage using the
    // same encoded cutoff, factor and UV scale that the depth pass used.
    constexpr uint32_t alpha = (uint32_t(AlphaMode::mask) | uint32_t(AlphaMode::blend)) << 5;
    if (((material.flags | p.material.flags) & alpha) &&
        (material.flags != p.material.flags || material.parameters[0] != p.material.parameters[0]))
        return false;
    return !motion.reset && geometry == p.geometry && alternate == p.alternate &&
           alternateRevision == p.alternateRevision && material.material == p.material.material &&
           texture == p.texture && material.effect == p.material.effect &&
           (revision == p.revision || !motion.previous_positions.empty());
}

// A patch added by frustum culling cannot occlude a previous pixel if its
// entire bounding sphere is outside the old view. Test the side planes
// only. Crossing the near or far plane can still change visibility.
bool MotionHistory::Surface::outside(const Frustum& view) const {
    for (const auto& [n, offset] : std::span(view.planes).first<4>()) {
        const float distance = dot(n, affine::origin(transform)) + offset;
        if (distance >= 0) continue;
        // Pull the plane into mesh space so nonuniform scale and shear are safe.
        const Vec3 local{dot(n, affine::column(transform, 0)), dot(n, affine::column(transform, 1)),
                         dot(n, affine::column(transform, 2))};
        if (distance * distance > radiusSquared * dot(local, local)) return true;
    }
    return false;
}

uint32_t MotionHistory::matrices(std::span<const Mat4> src) {
    static_assert(sizeof(Mat4) == 4 * sizeof(MotionWord));
    const size_t start = words.size();
    if (src.empty() || src.size() > (limit_ - start) / 4) return 0;
    words.resize(start + 4 * src.size());
    std::memcpy(words.data() + start, src.data(), src.size_bytes());
    return uint32_t(start);
}

uint32_t MotionHistory::positions(std::span<const Vec3> src) {
    const size_t start = words.size();
    if (src.empty() || src.size() > limit_ - start) return 0;
    for (const auto p : src)
        words.push_back({bits(p.x), bits(p.y), bits(p.z), bits(1)});
    return uint32_t(start);
}

VkResult MotionHistory::prepare(const Resources& r, const Camera& camera, const Lighting& lighting,
                                VkExtent2D output, VkExtent2D render, std::span<const Draw> draws,
                                const InstanceScene& scene, uint64_t predecessor) {
    enabled_                = lighting.antialiasing && lighting.temporal_aa;
    const auto& prev        = previous_;
    auto& cur               = pending_;
    cur.reference           = lighting.temporal_view == TemporalView::reference;
    constexpr uint32_t grid = temporal_reference_grid;
    if (enabled_) {
        cur.camera     = camera;
        cur.projection = view_projection(camera.position, camera.yaw, camera.pitch,
                                         float(output.width) / output.height, camera.nearest,
                                         camera.farthest, camera.focal_length);
    }
    // A reference never borrows samples from a different pose, a completed
    // grid or the interactive filter. Its phase counts successful submissions.
    const bool valid =
        enabled_ && predecessor && predecessor == prev.submission &&
        cur.reference == prev.reference &&
        (cur.reference ? (prev.phase < grid * grid && camera.position == prev.camera.position &&
                          cur.projection == prev.projection)
                       : !cameraCut(camera, prev.camera));
    const auto* sample = valid && !cur.reference ? jitter[prev.phase] : nullptr;
    uniforms           = {
        prev.projection,
        {sample ? sample[0] : 0, sample ? sample[1] : 0, float(render.width), float(render.height)},
        {output.width, output.height, uint32_t(lighting.temporal_view), 0}};
    if (valid) uniforms.set(TemporalUniforms::hasHistory);
    if (lighting.antialiasing) uniforms.set(TemporalUniforms::antialiasing);
    if (!enabled_) return VK_SUCCESS;
    if (lighting.reactive_sky) uniforms.set(TemporalUniforms::reactiveSky);
    if (lighting.resolve_confidence) uniforms.set(TemporalUniforms::resolveConfidence);

    if (cur.reference) {
        const auto index   = valid ? prev.phase : 0u;
        uniforms.jitter[0] = (index % grid + .5f) / grid - .5f;
        uniforms.jitter[1] = (index / grid + .5f) / grid - .5f;
        cur.phase          = index + 1;
        uniforms.frame[3] |= cur.phase << 16u;
    } else
        cur.phase = valid ? (prev.phase + 1) % std::size(jitter) : 0;
    if (!valid) uniforms.previousViewProjection = cur.projection;
    const auto count = scene.instances.size();
    limit_           = r.maxStorageBytes / sizeof(MotionWord);
    // One uvec4 per ordinary draw, three per actor, then variable length data.
    // A failed optional append invalidates just that object's correspondence.
    const size_t records = std::max<size_t>(1, draws.size() + 3 * count);
    if (records > limit_) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    words.assign(records, {});
    cur.objects.clear();
    cur.objects.reserve(draws.size());
    cur.draws.clear();
    cur.draws.reserve(draws.size());
    cur.rigidCoverage = !count && !lighting.reactive_sky;
    cur.builtin       = !cur.reference && !lighting.effect.slot && !lighting.probe_rays &&
                  !lighting.resolve_confidence;
    sameMaterials_ = valid && prev.draws.size() == draws.size();
    for (uint32_t i = 0; i < draws.size(); ++i) {
        cur.objects.emplace_back(key(draws[i]), i);
        cur.draws.emplace_back(r, draws[i], lighting.effect);
        const auto& d    = draws[i];
        const auto& item = cur.draws.back();
        cur.builtin &= item.material.effect == 0;
        if (sameMaterials_) {
            const auto& old = prev.draws[i];
            sameMaterials_  = item.material == old.material && item.casts == old.casts;
        }
        if (d.lod || d.motion.reactive || !d.motion.previous_positions.empty())
            cur.rigidCoverage = false;
        if (d.material.alpha.mode == AlphaMode::blend)
            uniforms.set(TemporalUniforms::transparentLayers);
    }
    match(cur.objects, prev.objects);
    // Mixed coverage is reusable only where both submissions contain the
    // same rigid depth coverage. The resolve also limits parallax per tap
    // and excludes the clip planes, which can move slightly with altitude.
    bool rigid = valid && cur.rigidCoverage && prev.rigidCoverage &&
                 camera.nearest == prev.camera.nearest &&
                 std::abs(camera.farthest - prev.camera.farthest) <= .01f * camera.farthest;
    size_t paired      = 0;
    const float aspect = float(output.width) / output.height;
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& d = draws[i];
        words[i][0]   = token(i) | flag(d);
        if (!valid || flag(d)) continue;
        const auto j = matches_[i];
        if (j != i) sameMaterials_ = false;
        if (j == missing) {
            if (rigid && !cur.draws[i].outside(uniforms.visibility(prev.camera, aspect, true)))
                rigid = false;
            continue;
        }
        ++paired;
        if (!cur.draws[i].matches(prev.draws[j], d.motion)) {
            rigid = false;
            continue;
        }
        const auto& old = prev.draws[j].transform;
        if ((rigid || !d.object_id) && cur.draws[i].transform != old) {
            rigid = false;
            if (!d.object_id) continue;
        }
        const auto matrix = matrices({&old, 1});
        const auto local  = positions(d.motion.previous_positions);
        if (matrix && (local || d.motion.previous_positions.empty()))
            words[i] = {token(i), token(j), matrix, local};
        else
            rigid = false;
    }
    // A removed object is safe only if it also misses the entire new view.
    // Do this reverse check only on frames where a draw actually disappeared.
    if (rigid && paired < prev.draws.size()) {
        retained_.assign(prev.draws.size(), 0);
        for (const auto j : matches_)
            if (j != missing) retained_[j] = 1;
        const auto view = uniforms.visibility(camera, aspect, true);
        for (size_t j = 0; j < prev.draws.size(); ++j)
            if (!retained_[j] && !prev.draws[j].outside(view)) {
                rigid = false;
                break;
            }
    }
    if (rigid) {
        uniforms.set(TemporalUniforms::rigidScene);
        if (smallDepthChange(camera, prev.camera, aspect))
            uniforms.set(TemporalUniforms::smallDepthChange);
        if (camera.position == prev.camera.position) {
            uniforms.set(TemporalUniforms::fixedEye);
            if (cur.projection == prev.projection && camera.farthest == prev.camera.farthest)
                uniforms.set(TemporalUniforms::fixedView);
        }
    }

    cur.actors.clear();
    cur.models.clear();
    cur.instances.assign(scene.instances.begin(), scene.instances.end());
    cur.joints = count ? scene.joints : 0;
    cur.palette.clear();
    if (!count) return VK_SUCCESS;
    cur.palette.assign(scene.poses.begin(), scene.poses.end());
    cur.actors.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
        cur.actors.emplace_back(cur.instances[i].object_id.value, i);
    match(cur.actors, prev.actors);
    resets_.clear();
    for (auto id : scene.reset_motion)
        resets_.push_back(id.value);
    std::ranges::sort(resets_);
    // Share both the previous model transforms and palette across actors.
    // The palette address uses the previous actor's pose, even if the
    // application has reused every pose slot since the last submission.
    const auto palette = valid && cur.joints == prev.joints ? matrices(prev.palette) : 0;
    const bool reuse   = valid && cur.joints == prev.joints && (!cur.joints || palette);
    modelOffsets_.clear();
    positionOffsets_.clear();
    if (reuse) {
        modelOffsets_.reserve(prev.models.size());
        for (const auto& m : prev.models)
            modelOffsets_.push_back(matrices({&m.transform, 1}));
    }
    cur.models.reserve(scene.models.size() * 2);
    positionOffsets_.reserve(scene.models.size() * 2);
    for (const auto& model : scene.models)
        for (const auto* d : {&model.near_mesh, &model.far_mesh}) {
            cur.models.emplace_back(r, *d, lighting.effect);
            if (d->material.alpha.mode == AlphaMode::blend)
                uniforms.set(TemporalUniforms::transparentLayers);
            positionOffsets_.push_back(reuse ? positions(d->motion.previous_positions) : 0);
        }
    for (uint32_t i = 0; i < count; ++i) {
        const auto& actor = cur.instances[i];
        const auto id     = actor.object_id.value;
        const auto& model = scene.models[actor.model];
        const auto base   = draws.size() + 3 * i;
        auto& record      = words[base];
        record = {token(draws.size() + i), 0, flag(model.near_mesh), flag(model.far_mesh)};
        if (!reuse || (!resets_.empty() && std::ranges::binary_search(resets_, id))) continue;
        const auto j = matches_[i];
        if (j == missing) continue;
        const auto& old  = prev.instances[j];
        const auto delta = actor.position + old.position * -1.f;
        const auto jump  = std::max(2.f, 4 * model.radius * std::max(actor.scale, old.scale));
        if (dot(delta, delta) > jump * jump) continue;
        record[1]       = token(prev.draws.size() + j);
        words[base + 1] = {bits(old.position.x), bits(old.position.y), bits(old.position.z),
                           bits(old.yaw)};
        words[base + 2] = {bits(old.scale), palette + 4 * old.pose * cur.joints, 0, 0};
        for (uint32_t lod = 0; lod < 2; ++lod) {
            const auto& d    = lod ? model.far_mesh : model.near_mesh;
            const uint32_t a = 2 * actor.model + lod, b = 2 * old.model + lod;
            if (!flag(d) && cur.models[a].matches(prev.models[b], d.motion) &&
                (positionOffsets_[a] || d.motion.previous_positions.empty())) {
                record[2 + lod]          = modelOffsets_[b];
                words[base + 2][2 + lod] = positionOffsets_[a];
            }
        }
    }
    return VK_SUCCESS;
}

void MotionHistory::finish(const Lighting& lighting, PointLight primary, bool builtin,
                           bool updated) {
    auto& cur        = pending_;
    const auto& prev = previous_;
    cur.stationary   = 0;
    cur.builtin &= builtin && cur.rigidCoverage;
    if (!cur.builtin) return;
    cur.light = {primary,
                 lighting.sun_direction,
                 lighting.sun_radiance,
                 lighting.shadow_center,
                 lighting.environment,
                 lighting.exposure,
                 lighting.shadow_extent,
                 lighting.render_scale,
                 lighting.shadows,
                 lighting.cascaded_shadows,
                 lighting.cull_shadow_casters,
                 lighting.geometry,
                 lighting.light_mode,
                 lighting.local_shadows};
    cur.points.assign(lighting.points.begin(), lighting.points.end());
    cur.spots.assign(lighting.spots.begin(), lighting.spots.end());
    // Graph continuity already checks the shading layer, environment
    // lifetime and static probe snapshot. Any new shadow map changes the
    // input even if the emitter itself has not moved.
    if (!uniforms.has(TemporalUniforms::rigidScene) || !prev.builtin) return;
    if (!sameMaterials_ || updated || cur.light != prev.light || cur.points != prev.points ||
        cur.spots != prev.spots) {
        uniforms.set(TemporalUniforms::changedShading);
        return;
    }
    uniforms.set(TemporalUniforms::steadyShading);
    if (uniforms.has(TemporalUniforms::fixedView)) {
        cur.stationary = std::min(prev.stationary + 1, 24u);
        uniforms.frame[3] |= cur.stationary << 16u;
    }
}

void MotionHistory::submitted(uint64_t submission) {
    if (!enabled_) {
        previous_.submission = 0;
        return;
    }
    pending_.submission = submission;
    std::swap(previous_, pending_);
}
}  // namespace gpu
