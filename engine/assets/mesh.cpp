#include "assets/mesh.h"

#include <memory>
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

namespace assets {
// Mesh-local coordinates. The caller supplies the transform and material.
bool load_mesh(const char* path, Geometry& out) {
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    if (cgltf_parse_file(&options, path, &raw) != cgltf_result_success) return false;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, raw, path) != cgltf_result_success ||
        cgltf_validate(raw) != cgltf_result_success || !raw->meshes_count)
        return false;
    const auto& mesh = raw->meshes[0];
    Geometry geometry;
    for (size_t i = 0; i < mesh.primitives_count; ++i) {
        const auto& part      = mesh.primitives[i];
        const auto* positions = cgltf_find_accessor(&part, cgltf_attribute_type_position, 0);
        const auto* normals   = cgltf_find_accessor(&part, cgltf_attribute_type_normal, 0);
        const auto* uvs       = cgltf_find_accessor(&part, cgltf_attribute_type_texcoord, 0);
        if (part.type != cgltf_primitive_type_triangles || !positions || !normals || !uvs)
            return false;
        const size_t base = geometry.vertices.size();
        if (positions->count > UINT32_MAX - base) return false;
        for (size_t j = 0; j < positions->count; ++j) {
            Vertex v{};
            if (!cgltf_accessor_read_float(positions, j, v.position, 3) ||
                !cgltf_accessor_read_float(normals, j, v.normal, 3) ||
                !cgltf_accessor_read_float(uvs, j, v.uv, 2))
                return false;
            geometry.vertices.push_back(v);
        }
        const size_t count = part.indices ? part.indices->count : positions->count;
        if (count % 3 || count > UINT32_MAX - geometry.indices.size()) return false;
        for (size_t j = 0; j < count; ++j) {
            size_t idx = part.indices ? cgltf_accessor_read_index(part.indices, j) : j;
            if (idx >= positions->count) return false;
            geometry.indices.push_back(static_cast<uint32_t>(base + idx));
        }
    }
    if (geometry.indices.empty()) return false;
    out = std::move(geometry);
    return true;
}
}  // namespace assets
