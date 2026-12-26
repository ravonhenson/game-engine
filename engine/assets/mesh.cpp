#include "assets/mesh.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

namespace assets {
static bool read_material(const char* path, const cgltf_material& material, Primitive& dst) {
    if (material.alpha_mode != cgltf_alpha_mode_opaque) return false;
    const auto& pbr                   = material.pbr_metallic_roughness;
    const cgltf_texture_view* views[] = {&pbr.base_color_texture, &material.normal_texture,
                                         &pbr.metallic_roughness_texture,
                                         &material.occlusion_texture};
    for (size_t i = 0; i < 4; ++i) {
        const auto& view = *views[i];
        if (!view.texture) continue;
        auto image = view.texture->image;
        if (view.texcoord != 0 || view.has_transform || !image || !image->uri) return false;
        std::string uri = image->uri;
        uri.resize(cgltf_decode_uri(uri.data()));
        if (uri.find(':') != std::string::npos || std::filesystem::path(uri).is_absolute())
            return false;
        dst.maps[i] = (std::filesystem::path(path).parent_path() / uri).string();
    }
    std::copy_n(pbr.base_color_factor, 3, dst.base);
    dst.metallic          = pbr.metallic_factor;
    dst.roughness         = pbr.roughness_factor;
    dst.normalScale       = material.normal_texture.scale;
    dst.occlusionStrength = material.occlusion_texture.scale;
    return true;
}

static bool load(const char* path, Geometry* merged, std::vector<Primitive>* parts) {
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    if (cgltf_parse_file(&options, path, &raw) != cgltf_result_success) return false;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, raw, path) != cgltf_result_success ||
        cgltf_validate(raw) != cgltf_result_success || !raw->meshes_count)
        return false;
    const auto& mesh = raw->meshes[0];

    for (size_t i = 0; i < mesh.primitives_count; ++i) {
        const auto& part = mesh.primitives[i];
        if (parts) {
            auto& primitive = parts->emplace_back();
            if (part.material && !read_material(path, *part.material, primitive)) return false;
        }
        auto& geometry        = merged ? *merged : parts->back().geometry;
        const auto* tangents  = cgltf_find_accessor(&part, cgltf_attribute_type_tangent, 0);
        const auto* positions = cgltf_find_accessor(&part, cgltf_attribute_type_position, 0);
        const auto* normals   = cgltf_find_accessor(&part, cgltf_attribute_type_normal, 0);
        const auto* joints    = cgltf_find_accessor(&part, cgltf_attribute_type_joints, 0);
        const auto* weights   = cgltf_find_accessor(&part, cgltf_attribute_type_weights, 0);
        if (!!joints != !!weights || cgltf_find_accessor(&part, cgltf_attribute_type_joints, 1))
            return false;
        const auto* uvs = cgltf_find_accessor(&part, cgltf_attribute_type_texcoord, 0);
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
            if (tangents && !cgltf_accessor_read_float(tangents, j, v.tangent, 4)) return false;
            if (joints) {
                cgltf_uint ids[4]{};
                float w[4]{};
                if (!cgltf_accessor_read_uint(joints, j, ids, 4) ||
                    !cgltf_accessor_read_float(weights, j, w, 4) || w[0] != 1.f || w[1] || w[2] ||
                    w[3])
                    return false;
                v.joint = ids[0];
            }
            geometry.vertices.push_back(v);
        }
        const size_t count = part.indices ? part.indices->count : positions->count;
        if (!count || count % 3 || count > UINT32_MAX - geometry.indices.size()) return false;
        for (size_t j = 0; j < count; ++j) {
            size_t idx = part.indices ? cgltf_accessor_read_index(part.indices, j) : j;
            if (idx >= positions->count) return false;
            geometry.indices.push_back(static_cast<uint32_t>(base + idx));
        }
    }
    return mesh.primitives_count > 0;
}

bool load_model(const char* path, std::vector<Primitive>& out) {
    std::vector<Primitive> parts;
    if (!load(path, nullptr, &parts)) return false;
    out = std::move(parts);
    return true;
}
bool load_mesh(const char* path, Geometry& out) {
    Geometry geometry;
    if (!load(path, &geometry, nullptr)) return false;
    out = std::move(geometry);
    return true;
}
}  // namespace assets
