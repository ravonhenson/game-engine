#pragma once

#include <memory>

#include "assets/library.h"
#include "cgltf.h"

namespace assets::gltf {
using File = std::unique_ptr<cgltf_data, decltype(&cgltf_free)>;

inline const char* reason(cgltf_result code) {
    switch (code) {
        case cgltf_result_data_too_short: return "truncated data or accessor outside its buffer";
        case cgltf_result_unknown_format: return "expected glTF 2.0 JSON or GLB";
        case cgltf_result_invalid_json: return "invalid JSON";
        case cgltf_result_invalid_gltf: return "invalid glTF structure or reference";
        case cgltf_result_file_not_found: return "file not found";
        case cgltf_result_io_error: return "file read failed";
        case cgltf_result_out_of_memory: return "out of memory";
        case cgltf_result_legacy_gltf: return "export the model as glTF 2.0";
        default: return "invalid glTF input";
    }
}
inline std::string relative_uri(std::string uri) {
    uri.resize(cgltf_decode_uri(uri.data()));
    if (uri.empty() || uri.find(':') != std::string::npos || uri.find('\0') != std::string::npos ||
        std::filesystem::path(uri).has_root_path())
        return {};
    return uri;
}

inline File open(const char* path, std::string* error = nullptr, const Catalog* catalog = nullptr) {
    auto fail = [&](const std::string& message) -> File {
        if (error) *error = std::string(path ? path : "(null)") + ": " + message;
        return {nullptr, cgltf_free};
    };
    if (error) error->clear();
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    if (!path || !*path) return fail("supply a model filename");
    auto result = cgltf_parse_file(&options, path, &raw);
    if (result != cgltf_result_success) return fail(std::string("parse failed, ") + reason(result));
    File data(raw, cgltf_free);
    if (!raw->asset.version || std::string_view(raw->asset.version) != "2.0")
        return fail("export the model as glTF 2.0");
    if (!raw->meshes_count) return fail("the file contains no meshes");
    for (size_t i = 0; i < raw->buffers_count; ++i) {
        const auto& buffer = raw->buffers[i];
        const auto label   = "buffer " + std::to_string(i) + " ";
        if (!buffer.uri) {
            if (i || !raw->bin || raw->bin_size < buffer.size)
                return fail(label + "has no complete GLB binary chunk");
            continue;
        }
        const std::string_view encoded(buffer.uri);
        if (encoded.starts_with("data:")) {
            const auto comma = encoded.find(',');
            if (comma == encoded.npos || !encoded.substr(0, comma).ends_with(";base64"))
                return fail(label + "requires a base64 data URI");
            const auto body      = encoded.substr(comma + 1);
            const size_t padding = body.ends_with("==") ? 2 : body.ends_with("=") ? 1 : 0;
            if ((body.size() - padding) * 3 / 4 < buffer.size)
                return fail(label + "base64 data shorter than declared byteLength");
            continue;
        }
        const auto uri = relative_uri(buffer.uri);
        if (uri.empty()) return fail(label + "requires a relative path");
        const auto file = std::filesystem::path(path).parent_path() / uri;
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec || (catalog && !catalog->identify(file)))
            return fail(label + uri + " missing or outside the asset root");
        if (size < buffer.size)
            return fail(label + uri + " is shorter than its declared byteLength");
    }
    result = cgltf_load_buffers(&options, raw, path);
    if (result != cgltf_result_success)
        return fail(std::string("buffer load failed, ") + reason(result));
    result = cgltf_validate(raw);
    if (result != cgltf_result_success)
        return fail(std::string("validation failed, ") + reason(result));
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
