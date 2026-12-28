#pragma once

#include <memory>

#include "cgltf.h"

namespace assets::gltf {
using File = std::unique_ptr<cgltf_data, decltype(&cgltf_free)>;

inline File open(const char* path) {
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    if (!path || cgltf_parse_file(&options, path, &raw) != cgltf_result_success)
        return {nullptr, cgltf_free};
    File data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, raw, path) != cgltf_result_success ||
        cgltf_validate(raw) != cgltf_result_success || !raw->meshes_count)
        data.reset();
    return data;
}

// The mesh and animation readers must select the same skin for the first mesh.
inline const cgltf_skin* skin(const cgltf_data& data) {
    for (size_t i = 0; i < data.nodes_count; ++i) {
        const auto& node = data.nodes[i];
        if (node.mesh == data.meshes && node.skin) return node.skin;
    }
    return nullptr;
}
}  // namespace assets::gltf
