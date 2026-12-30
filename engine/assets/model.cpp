#include <algorithm>
#include <cmath>
#include <utility>

#include "assets/mesh.h"

namespace assets {
using namespace engine;
namespace {
Vec3 read(const float* v) {
    return {v[0], v[1], v[2]};
}
void write(float* v, Vec3 p) {
    v[0] = p.x;
    v[1] = p.y;
    v[2] = p.z;
}
Vec3 unit(Vec3 v) {
    const float length = std::sqrt(dot(v, v));
    return length > 0 ? v * (1 / length) : v;
}

// Preserve flat and smooth normals under non-uniform scales and shear. Mirroring
// reverses both triangle winding and the handedness of the tangent frame.
bool append(const Geometry& source, const Mat4& matrix, Geometry& result) {
    if (source.indices.empty() || source.indices.size() % 3 ||
        std::ranges::any_of(source.indices,
                            [&](uint32_t i) { return i >= source.vertices.size(); }) ||
        source.vertices.size() > UINT32_MAX - result.vertices.size() ||
        source.indices.size() > UINT32_MAX - result.indices.size())
        return false;
    const auto inverse = affine::inverse(matrix);
    if (!inverse) return false;
    const uint32_t base = uint32_t(result.vertices.size());
    const auto start    = result.indices.size();
    for (uint32_t i : source.indices)
        result.indices.push_back(i + base);
    result.vertices.insert(result.vertices.end(), source.vertices.begin(), source.vertices.end());
    if (matrix == affine::identity) return true;
    const bool mirror = dot(affine::cross(affine::column(matrix, 0), affine::column(matrix, 1)),
                            affine::column(matrix, 2)) < 0;
    if (mirror)
        for (size_t i = start; i < result.indices.size(); i += 3)
            std::swap(result.indices[i + 1], result.indices[i + 2]);
    for (size_t i = base; i < result.vertices.size(); ++i) {
        auto& v = result.vertices[i];
        write(v.position, affine::point(matrix, read(v.position)));
        const auto n = read(v.normal);
        write(v.normal,
              unit({dot(affine::column(*inverse, 0), n), dot(affine::column(*inverse, 1), n),
                    dot(affine::column(*inverse, 2), n)}));
        if (v.tangent[3] != 0) {
            write(v.tangent, unit(affine::vector(matrix, read(v.tangent))));
            if (mirror) v.tangent[3] *= -1;
        }
    }
    return true;
}
}  // namespace

bool Model::single_identity() const {
    if (size() != 1) return false;
    bool found = false;
    for (const auto& node : nodes) {
        if (!node.count) continue;
        if (found || node.world != affine::identity) return false;
        found = true;
    }
    return found;
}

bool merge(const Model& model, Geometry& out, std::string* error) {
    if (error) error->clear();
    Geometry result;
    for (const auto& node : model.nodes) {
        if (node.first > model.size() || node.count > model.size() - node.first) {
            if (error) *error = node.name + ": invalid mesh range";
            return false;
        }
        for (uint32_t i = 0; i < node.count; ++i) {
            if (!append(model[node.first + i].geometry, node.world, result)) {
                if (error)
                    *error = node.name +
                             ": invalid triangles, singular transform or merged mesh exceeds "
                             "32-bit indices";
                return false;
            }
        }
    }
    if (result.indices.empty()) {
        if (error) *error = "No triangles in the selected scene";
        return false;
    }
    out = std::move(result);
    return true;
}

bool load_model(const char* path, std::vector<Primitive>& out) {
    Model model;
    if (!load_model(path, model)) return false;
    std::vector<Primitive> parts;
    for (const auto& node : model.nodes)
        for (uint32_t i = 0; i < node.count; ++i) {
            auto& part = parts.emplace_back(model[node.first + i]);
            if (node.world != affine::identity) {
                Geometry local = std::move(part.geometry);
                part.geometry  = {};
                if (!append(local, node.world, part.geometry)) return false;
            }
        }
    out = std::move(parts);
    return true;
}
}  // namespace assets
