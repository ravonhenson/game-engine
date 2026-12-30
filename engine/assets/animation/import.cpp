#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

#include "assets/animation.h"
#include "gltf_file.h"

namespace assets {
namespace {
using namespace engine;
using namespace engine::animation;
using Value = std::array<float, 4>;

struct Key {
    float time;
    Value value;
};
using Curve = std::vector<Key>;
struct Channels {
    Curve translation, rotation, scale;
};

bool floats(const cgltf_accessor* a, cgltf_type type) {
    return a && a->type == type && a->component_type == cgltf_component_type_r_32f &&
           !a->normalized;
}

float dot4(const Value& a, const Value& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.f);
}

Value unit(Value value) {
    const float norm = dot4(value, value);
    if (!(norm > 0) || !std::isfinite(norm)) throw std::invalid_argument("invalid joint rotation");
    const float factor = 1 / std::sqrt(norm);
    for (auto& v : value)
        v *= factor;
    return value;
}

Value sample(const Curve& keys, float time, bool rotation = false) {
    const auto b = std::ranges::lower_bound(keys, time, {}, &Key::time);
    if (b == keys.end()) return keys.back().value;
    if (b == keys.begin() || b->time == time) return b->value;
    const auto& a = *(b - 1);
    const float u = (time - a.time) / (b->time - a.time);
    float left = 1 - u, right = u;
    if (rotation) {
        const auto cosine = dot4(a.value, b->value);
        if (std::abs(cosine) < .9995f) {
            const float angle = std::acos(std::abs(cosine));
            left              = std::sin((1 - u) * angle) / std::sin(angle);
            right             = std::sin(u * angle) / std::sin(angle);
        }
        if (cosine < 0) right = -right;
    }
    Value result{};
    for (unsigned k = 0; k < 4; ++k)
        result[k] = left * a.value[k] + right * b->value[k];
    return rotation ? unit(result) : result;
}

void read_curve(const cgltf_animation_sampler& s, Curve& curve, bool rotation) {
    if (!curve.empty() || !floats(s.input, cgltf_type_scalar) ||
        !floats(s.output, rotation ? cgltf_type_vec4 : cgltf_type_vec3) || !s.input->count ||
        s.input->count != s.output->count)
        throw std::invalid_argument("invalid or duplicate joint channel");
    if (s.interpolation != cgltf_interpolation_type_linear)
        throw std::invalid_argument("joint channels require LINEAR interpolation");
    curve.reserve(s.input->count);
    for (size_t i = 0; i < s.input->count; ++i) {
        Key key{};
        if (!cgltf_accessor_read_float(s.input, i, &key.time, 1) ||
            !cgltf_accessor_read_float(s.output, i, key.value.data(), rotation ? 4 : 3) ||
            !std::isfinite(key.time) || key.time < 0 || (i && key.time <= curve.back().time) ||
            !std::ranges::all_of(key.value, [](float f) { return std::isfinite(f); }))
            throw std::invalid_argument("invalid joint key");
        if (rotation) key.value = unit(key.value);
        curve.push_back(key);
    }
}

// Ozz uses normalized linear quaternion interpolation. Insert spherical samples
// for large rotations and preserve independent translation, rotation and scale keys.
Track merge(const Channels& channels, const Transform& rest) {
    std::vector<float> times;
    for (const auto* curve : {&channels.translation, &channels.rotation, &channels.scale})
        for (const auto& key : *curve)
            times.push_back(key.time);
    for (size_t i = 1; i < channels.rotation.size(); ++i) {
        const auto& a       = channels.rotation[i - 1];
        const auto& b       = channels.rotation[i];
        const float angle   = 2 * std::acos(std::min(1.f, std::abs(dot4(a.value, b.value))));
        const auto segments = static_cast<unsigned>(std::ceil(angle / .25f));
        for (unsigned j = 1; j < segments; ++j)
            times.push_back(std::lerp(a.time, b.time, float(j) / segments));
    }
    std::ranges::sort(times);
    times.erase(std::unique(times.begin(), times.end()), times.end());
    Track result;
    result.reserve(times.size());
    for (float t : times) {
        auto local = rest;
        if (!channels.translation.empty()) {
            const auto v      = sample(channels.translation, t);
            local.translation = {v[0], v[1], v[2]};
        }
        if (!channels.rotation.empty()) {
            const auto v   = sample(channels.rotation, t, true);
            local.rotation = {v[0], v[1], v[2], v[3]};
        }
        if (!channels.scale.empty()) {
            const auto v = sample(channels.scale, t);
            local.scale  = {v[0], v[1], v[2]};
        }
        result.push_back({t, local});
    }
    return result;
}

struct Hierarchy {
    const cgltf_data& data;
    std::vector<int> indices;
    std::vector<Joint> joints;

    explicit Hierarchy(const cgltf_data& data) : data(data), indices(data.nodes_count, -1) {}

    int add(const cgltf_node& node) {
        // Preserve intervening helper nodes even if they have no vertex weights.
        std::vector<const cgltf_node*> ancestors;
        int parent = -1;
        for (auto* p = &node; p; p = p->parent) {
            const int index = indices[p - data.nodes];
            if (index >= 0) {
                parent = index;
                break;
            }
            if (ancestors.size() >= data.nodes_count) throw std::invalid_argument("cyclic rig");
            ancestors.push_back(p);
        }
        while (!ancestors.empty()) {
            const auto* p = ancestors.back();
            ancestors.pop_back();
            Transform rest;
            if (p->has_matrix) {
                Mat4 matrix;
                std::copy_n(p->matrix, 16, matrix.begin());
                rest = animation::decompose(matrix);
            } else {
                const auto* t = p->translation;
                const auto* r = p->rotation;
                const auto* s = p->scale;
                rest          = {{t[0], t[1], t[2]}, {r[0], r[1], r[2], r[3]}, {s[0], s[1], s[2]}};
            }
            joints.push_back({parent, rest});
            parent                  = static_cast<int>(joints.size() - 1);
            indices[p - data.nodes] = parent;
        }
        return parent;
    }

    void import_clip(const cgltf_animation& anim, Rig& rig) const {
        std::vector<Channels> curves(joints.size());
        float duration = 0;
        bool targeted  = false;
        for (size_t i = 0; i < anim.channels_count; ++i) {
            const auto& channel = anim.channels[i];
            if (!channel.target_node) continue;
            const auto index = indices[channel.target_node - data.nodes];
            if (index < 0) continue;  // Other objects in this scene.
            auto& joint = curves[index];
            Curve* curve;
            switch (channel.target_path) {
                case cgltf_animation_path_type_translation: curve = &joint.translation; break;
                case cgltf_animation_path_type_rotation: curve = &joint.rotation; break;
                case cgltf_animation_path_type_scale: curve = &joint.scale; break;
                default: throw std::invalid_argument("unsupported joint channel");
            }
            read_curve(*channel.sampler, *curve, curve == &joint.rotation);
            duration = std::max(duration, curve->back().time);
            targeted = true;
        }
        if (!targeted) return;
        std::vector<Track> tracks;
        tracks.reserve(joints.size());
        for (size_t i = 0; i < joints.size(); ++i)
            tracks.push_back(merge(curves[i], joints[i].rest));
        // A single key at t=0 is a held pose.
        rig.clips.push_back({anim.name ? anim.name : "",
                             Clip(rig.skeleton, duration > 0 ? duration : 1.f, tracks)});
    }
};
}  // namespace

const engine::animation::Clip& Rig::clip(std::string_view name) const {
    const auto it = std::ranges::find(clips, name, &NamedClip::name);
    if (it == clips.end()) throw std::invalid_argument("unknown clip: " + std::string(name));
    return it->clip;
}

Rig load_rig(const Catalog& catalog, std::string_view id) {
    const auto file = catalog.resolve(id);
    if (!file) throw std::invalid_argument("missing animation asset: " + std::string(id));
    std::string error;
    const auto data = gltf::open(file->filename.c_str(), &error, &catalog);
    if (!data) throw std::invalid_argument(error);
    const auto* skin = gltf::skin(*data);
    if (!skin || !skin->joints_count)
        throw std::invalid_argument("first mesh has no skin: " + file->id);
    const auto* matrices = skin->inverse_bind_matrices;
    if (matrices && (!floats(matrices, cgltf_type_mat4) || matrices->count < skin->joints_count))
        throw std::invalid_argument("invalid inverse bind accessor");
    Hierarchy hierarchy(*data);
    std::vector<engine::animation::SkinJoint> bindings;
    std::vector<std::string> names;
    for (size_t i = 0; i < skin->joints_count; ++i) {
        const auto& node = *skin->joints[i];
        auto inverse     = engine::model_matrix(engine::Transform{});
        if (matrices && !cgltf_accessor_read_float(matrices, i, inverse.data(), 16))
            throw std::invalid_argument("invalid inverse bind matrix");
        bindings.push_back({static_cast<size_t>(hierarchy.add(node)), inverse});
        names.emplace_back(node.name ? node.name : "");
    }
    Rig result{engine::animation::Skeleton(hierarchy.joints, bindings), std::move(names), {}};
    for (size_t i = 0; i < data->animations_count; ++i)
        hierarchy.import_clip(data->animations[i], result);
    return result;
}
}  // namespace assets
