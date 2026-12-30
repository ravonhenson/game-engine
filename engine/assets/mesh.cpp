#include "assets/mesh.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string_view>

#include "assets/cooked.h"
#define CGLTF_IMPLEMENTATION
#include "gltf_file.h"

namespace assets {
using Images = std::vector<std::shared_ptr<const EmbeddedImage>>;

static bool read_embedded(const cgltf_image& source, EmbeddedImage& image) {
    if (const auto* view = source.buffer_view) {
        if (source.uri || !source.mime_type || !view->size || !view->buffer ||
            view->offset > view->buffer->size || view->size > view->buffer->size - view->offset)
            return false;
        image.mime = source.mime_type;
        if (image.mime != "image/png" && image.mime != "image/jpeg") return false;
        const auto* bytes = cgltf_buffer_view_data(view);
        if (!bytes) return false;
        image.bytes.assign(bytes, bytes + view->size);
        return true;
    }
    std::string_view uri(source.uri);
    const auto comma = uri.find(',');
    if (comma == uri.npos) return false;
    const auto header = uri.substr(0, comma);
    if (header == "data:image/png;base64")
        image.mime = "image/png";
    else if (header == "data:image/jpeg;base64")
        image.mime = "image/jpeg";
    else
        return false;
    const auto text = uri.substr(comma + 1);
    if (text.empty() || text.size() % 4) return false;
    const size_t padding = text.ends_with("==") ? 2 : text.ends_with("=") ? 1 : 0;
    const size_t size    = text.size() / 4 * 3 - padding;
    cgltf_options options{};
    void* raw = nullptr;
    if (cgltf_load_buffer_base64(&options, size, text.data(), &raw) != cgltf_result_success)
        return false;
    std::unique_ptr<uint8_t, decltype(&std::free)> bytes(static_cast<uint8_t*>(raw), std::free);
    image.bytes.assign(bytes.get(), bytes.get() + size);
    return true;
}

// cgltf keeps unrecognized extension objects as JSON. Use its tokenizer
// for the MSFT_texture_dds source index, with the same bounds as a core image.
static const cgltf_image* texture_source(const cgltf_data& data, const cgltf_texture& texture) {
    for (size_t i = 0; i < texture.extensions_count; ++i) {
        const auto& ext = texture.extensions[i];
        if (std::string_view(ext.name) != "MSFT_texture_dds") continue;
        const std::string_view json(ext.data);
        jsmn_parser parser{};
        jsmn_init(&parser);
        jsmntok_t tokens[3]{};
        const auto count = jsmn_parse(&parser, json.data(), json.size(), tokens, std::size(tokens));
        if (count == 3 && tokens[0].type == JSMN_OBJECT && tokens[1].type == JSMN_STRING &&
            json.substr(tokens[1].start, tokens[1].end - tokens[1].start) == "source" &&
            tokens[2].type == JSMN_PRIMITIVE) {
            size_t index{};
            const auto end    = json.data() + tokens[2].end;
            const auto parsed = std::from_chars(json.data() + tokens[2].start, end, index);
            if (parsed.ec == std::errc{} && parsed.ptr == end && index < data.images_count) {
                const auto& image = data.images[index];
                if (image.uri && !image.buffer_view &&
                    (std::string_view(image.uri).ends_with(".dds") ||
                     std::string_view(image.uri).ends_with(".DDS")))
                    return &image;
            }
        }
        throw std::invalid_argument(
            "MSFT_texture_dds requires a source index for an external DDS image");
    }
    return texture.image;
}

static void read_material(const char* path, const cgltf_data& data, Images& images,
                          const cgltf_material& material, Primitive& dst) {
    if (material.alpha_mode == cgltf_alpha_mode_mask) dst.alpha.mode = engine::AlphaMode::mask;
    if (material.alpha_mode == cgltf_alpha_mode_blend) dst.alpha.mode = engine::AlphaMode::blend;
    dst.alpha.factor = material.pbr_metallic_roughness.base_color_factor[3];
    dst.alpha.cutoff = material.alpha_cutoff;
    if (!dst.alpha.valid()) throw std::invalid_argument("invalid alpha factor or cutoff");
    if (material.name) dst.material_name = material.name;
    const auto& pbr                   = material.pbr_metallic_roughness;
    const cgltf_texture_view* views[] = {&pbr.base_color_texture, &material.normal_texture,
                                         &pbr.metallic_roughness_texture,
                                         &material.occlusion_texture, &material.emissive_texture};
    static_assert(std::size(views) == map_count);
    for (size_t i = 0; i < map_count; ++i) {
        const auto& view = *views[i];
        if (!view.texture) continue;
        auto image             = texture_source(data, *view.texture);
        const std::string slot = map_names[i];
        if (view.texcoord != 0 || view.has_transform)
            throw std::invalid_argument(slot + " needs UV0 without a texture transform");
        if (!image) throw std::invalid_argument(slot + " has no PNG, JPEG or DDS source");
        if (image->buffer_view ||
            (image->uri && std::string_view(image->uri).starts_with("data:"))) {
            const auto index = cgltf_image_index(&data, image);
            auto& cached     = images[index];
            if (!cached) {
                auto encoded   = std::make_shared<EmbeddedImage>();
                encoded->index = index;
                if (!read_embedded(*image, *encoded))
                    throw std::invalid_argument(slot + " image " + std::to_string(index) +
                                                " has invalid embedded data, use PNG or JPEG");
                cached = std::move(encoded);
            }
            dst.embedded[i] = cached;
            continue;
        }
        const auto uri = gltf::relative_uri(image->uri ? image->uri : "");
        if (uri.empty()) throw std::invalid_argument(slot + " expects a relative image URI");
        dst.maps[i] = (std::filesystem::path(path).parent_path() / uri).string();
    }
    std::copy_n(pbr.base_color_factor, 3, dst.base);
    dst.unlit = material.unlit;
    const float strength =
        material.has_emissive_strength ? material.emissive_strength.emissive_strength : 1.f;
    for (size_t c = 0; c < 3; ++c) {
        dst.emissive[c] = material.emissive_factor[c] * strength;
        if (!std::isfinite(dst.emissive[c]) || dst.emissive[c] < 0)
            throw std::invalid_argument("expected finite nonnegative emissive color");
    }
    for (float value : {dst.base[0], dst.base[1], dst.base[2], pbr.metallic_factor,
                        pbr.roughness_factor, material.occlusion_texture.scale})
        if (!(value >= 0 && value <= 1))
            throw std::invalid_argument("material factor outside [0,1]");
    if (!std::isfinite(material.normal_texture.scale))
        throw std::invalid_argument("non-finite normal scale");
    dst.metallic          = pbr.metallic_factor;
    dst.roughness         = pbr.roughness_factor;
    dst.normalScale       = material.normal_texture.scale;
    dst.occlusionStrength = material.occlusion_texture.scale;
}

static bool unsigned_channel(const cgltf_accessor& attr) {
    return attr.component_type == cgltf_component_type_r_8u ||
           attr.component_type == cgltf_component_type_r_16u;
}

static void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

// glTF calls for per-face normals when no normals were exported. Split the
// indexed vertices at triangle boundaries so corners are not smoothed together.
static void flat_normals(Geometry& geom) {
    using namespace engine;
    auto p = [&](size_t i) {
        const auto& v = geom.vertices[geom.indices[i]].position;
        return Vec3{v[0], v[1], v[2]};
    };
    std::vector<Vertex> split;
    split.reserve(geom.indices.size());
    for (size_t i = 0; i < geom.indices.size(); i += 3) {
        const auto a    = p(i);
        const Vec3 n    = affine::cross(p(i + 1) + a * (-1), p(i + 2) + a * (-1));
        const auto norm = std::sqrt(dot(n, n));
        const auto unit = norm > 0 ? n * (1 / norm) : Vec3{0, 1, 0};
        for (size_t k = i; k < i + 3; ++k) {
            auto v      = geom.vertices[geom.indices[k]];
            v.normal[0] = unit.x;
            v.normal[1] = unit.y;
            v.normal[2] = unit.z;
            std::fill_n(v.tangent, 4, 0.f);
            split.push_back(v);
            geom.indices[k] = uint32_t(k);
        }
    }
    geom.vertices = std::move(split);
}

static void read_geometry(const cgltf_primitive& part, Primitive& dst) {
    const auto* positions = cgltf_find_accessor(&part, cgltf_attribute_type_position, 0);
    const auto* normals   = cgltf_find_accessor(&part, cgltf_attribute_type_normal, 0);
    const auto* uvs       = cgltf_find_accessor(&part, cgltf_attribute_type_texcoord, 0);
    const auto* colors    = cgltf_find_accessor(&part, cgltf_attribute_type_color, 0);
    const auto* tangents  = cgltf_find_accessor(&part, cgltf_attribute_type_tangent, 0);
    const auto* joints    = cgltf_find_accessor(&part, cgltf_attribute_type_joints, 0);
    const auto* weights   = cgltf_find_accessor(&part, cgltf_attribute_type_weights, 0);
    require(!part.has_draco_mesh_compression, "export without Draco compression");
    require(part.type == cgltf_primitive_type_triangles, "triangulate the mesh before exporting");
    require(positions && positions->type == cgltf_type_vec3 && positions->count <= UINT32_MAX,
            "expected VEC3 POSITION");
    require(!normals || normals->type == cgltf_type_vec3, "expected VEC3 NORMAL");
    require(!tangents || tangents->type == cgltf_type_vec4, "expected VEC4 TANGENT");
    require(!uvs || uvs->type == cgltf_type_vec2, "expected VEC2 TEXCOORD_0");
    require(!colors || ((colors->type == cgltf_type_vec3 || colors->type == cgltf_type_vec4) &&
                        (colors->component_type == cgltf_component_type_r_32f ||
                         (colors->normalized && unsigned_channel(*colors)))),
            "COLOR_0 requires float or normalized byte/short VEC3 or VEC4");
    if (!uvs)
        for (size_t i = 0; i < dst.maps.size(); ++i)
            require(dst.maps[i].empty() && !dst.embedded[i],
                    "textured material requires TEXCOORD_0");
    require(bool(joints) == bool(weights), "export JOINTS_0 and WEIGHTS_0 together");
    for (size_t k = 0; k < part.attributes_count; ++k) {
        const auto& attr = part.attributes[k];
        if (attr.type == cgltf_attribute_type_joints || attr.type == cgltf_attribute_type_weights)
            require(attr.index == 0, "only four joint influences per vertex are supported");
    }
    if (joints) {
        require(joints->type == cgltf_type_vec4 && unsigned_channel(*joints) && !joints->normalized,
                "JOINTS_0 requires unsigned byte or short VEC4");
        require(weights->type == cgltf_type_vec4 &&
                    (weights->normalized ? unsigned_channel(*weights)
                                         : weights->component_type == cgltf_component_type_r_32f),
                "WEIGHTS_0 requires float or normalized VEC4");
    }
    auto& geom = dst.geometry;
    geom.vertices.resize(positions->count);
    for (size_t j = 0; j < positions->count; ++j) {
        auto& v   = geom.vertices[j];
        auto read = [&](const cgltf_accessor* attr, auto& values) {
            if (!attr) return;
            require(cgltf_accessor_read_float(attr, j, values, std::size(values)),
                    "unreadable vertex attribute, expand sparse accessors");
            for (float f : values)
                require(std::isfinite(f), "non-finite vertex attribute");
        };
        read(positions, v.position);
        read(normals, v.normal);
        read(uvs, v.uv);
        read(tangents, v.tangent);
        if (colors) {
            float rgba[4]{};
            read(colors, rgba);
            if (colors->type == cgltf_type_vec3) rgba[3] = 1;
            for (size_t k = 0; k < 4; ++k) {
                require(rgba[k] >= 0 && rgba[k] <= 1, "COLOR_0 value outside [0,1]");
                v.color[k] = uint8_t(rgba[k] * 255.f + .5f);
            }
        }
        if (joints) {
            cgltf_uint ids[4]{};
            require(cgltf_accessor_read_uint(joints, j, ids, 4) &&
                        cgltf_accessor_read_float(weights, j, v.weights.data(), 4),
                    "unreadable joint or weight data");
            float sum = 0;
            for (unsigned k = 0; k < 4; ++k) {
                const float w = v.weights[k];
                require(w >= 0 && w <= 1, "joint weight outside [0,1]");
                if (w == 0) continue;
                v.joints[k] = uint16_t(ids[k]);
                sum += w;
            }
            require(std::isnormal(sum), "zero joint weight sum");
            for (auto& w : v.weights)
                w /= sum;
        }
    }
    const size_t count = part.indices ? part.indices->count : positions->count;
    require(count && count % 3 == 0 && count <= UINT32_MAX, "invalid triangle index count");
    require(!part.indices || !part.indices->is_sparse, "expand sparse indices before exporting");
    geom.indices.reserve(count);
    for (size_t j = 0; j < count; ++j) {
        const size_t idx = part.indices ? cgltf_accessor_read_index(part.indices, j) : j;
        require(idx < positions->count, "triangle index outside POSITION range");
        geom.indices.push_back(uint32_t(idx));
    }
    if (!normals) flat_normals(geom);
}

static bool import_gltf(const char* path, Model& out, bool materials, std::string* error,
                        const Catalog* catalog) {
    const auto data = gltf::open(path, error, catalog);
    if (!data) return false;
    // Required extensions change the meaning of the asset. Never silently
    // replace them with the optional core fallback.
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        const std::string_view ext(data->extensions_required[i]);
        if (ext == "KHR_lights_punctual" &&
            std::ranges::all_of(std::span(data->lights, data->lights_count), [](const auto& light) {
                return light.type == cgltf_light_type_point ||
                       light.type == cgltf_light_type_directional ||
                       light.type == cgltf_light_type_spot;
            }))
            continue;
        if (ext == "KHR_materials_unlit" || ext == "KHR_materials_emissive_strength" ||
            ext == "KHR_mesh_quantization" || ext == "MSFT_texture_dds")
            continue;
        if (!materials && (ext.starts_with("KHR_materials_") || ext.starts_with("KHR_texture_") ||
                           ext.starts_with("EXT_texture_")))
            continue;
        if (error)
            *error = std::string(path) + ": unsupported required extension " + std::string(ext) +
                     ", export a core glTF 2.0 fallback";
        return false;
    }
    Model model;
    Images images(materials ? data->images_count : 0);
    std::string where;
    try {
        // Traverse the selected scene only. Some exporters omit scenes or even
        // nodes, in which case use all roots or the mesh definitions directly.
        const auto* scene = data->scene ? data->scene : data->scenes_count ? data->scenes : nullptr;
        if (scene && scene->name) model.name = scene->name;
        struct Visit {
            const cgltf_node* node;
            const cgltf_mesh* mesh;
            uint32_t parent;
        };
        std::vector<Visit> stack;
        auto push = [&](const cgltf_node* node, uint32_t parent) {
            stack.push_back({node, node->mesh, parent});
        };
        if (scene) {
            for (size_t i = scene->nodes_count; i > 0; --i)
                push(scene->nodes[i - 1], Node::root);
        } else if (data->nodes_count) {
            for (size_t i = data->nodes_count; i > 0; --i)
                if (!data->nodes[i - 1].parent) push(&data->nodes[i - 1], Node::root);
        } else {
            for (size_t i = data->meshes_count; i > 0; --i)
                stack.push_back({nullptr, &data->meshes[i - 1], Node::root});
        }
        std::vector<bool> visited(data->nodes_count);
        std::vector<uint32_t> ranges(data->meshes_count, Node::root);
        while (!stack.empty()) {
            auto [source, mesh, parent] = stack.back();
            stack.pop_back();
            require(model.nodes.size() < UINT32_MAX, "too many scene nodes");
            const auto index = uint32_t(model.nodes.size());
            auto& node       = model.nodes.emplace_back();
            node.parent      = parent;
            where.clear();
            if (source) {
                const auto id = cgltf_node_index(data.get(), source);
                node.name     = source->name ? source->name : "Node " + std::to_string(id);
                where         = "node " + std::to_string(id) + " (" + node.name + "), ";
                require(!visited[id], "node appears twice or has a parent cycle");
                visited[id] = true;
                if (source->camera && source->camera->type == cgltf_camera_type_perspective) {
                    const auto& camera = source->camera->data.perspective;
                    node.camera = {camera.yfov, camera.znear, camera.has_zfar ? camera.zfar : 0.f};
                    require(node.camera.yfov && node.camera.valid(), "invalid perspective camera");
                }
                if (const auto* l = source->light) {
                    require(l->type == cgltf_light_type_directional ||
                                l->type == cgltf_light_type_point ||
                                l->type == cgltf_light_type_spot,
                            "unknown punctual light");
                    const auto type = l->type == cgltf_light_type_point  ? Light::Type::point
                                      : l->type == cgltf_light_type_spot ? Light::Type::spot
                                                                         : Light::Type::directional;
                    const engine::Vec3 color{l->color[0], l->color[1], l->color[2]};
                    node.light = {type, color * l->intensity, l->range};
                    if (type == Light::Type::spot) {
                        node.light.inner = l->spot_inner_cone_angle;
                        node.light.outer = l->spot_outer_cone_angle;
                    }
                    require(node.light.valid(), "invalid punctual light");
                }
                require(!source->has_mesh_gpu_instancing,
                        "expand EXT_mesh_gpu_instancing into scene nodes");
                require(!(source->has_matrix &&
                          (source->has_scale || source->has_rotation || source->has_translation)),
                        "use either a matrix or translation, rotation and scale");
                cgltf_node_transform_local(source, node.local.data());
                require(node.local[3] == 0 && node.local[7] == 0 && node.local[11] == 0 &&
                            node.local[15] == 1,
                        "expected an affine transform");
                node.world = parent == Node::root
                                 ? node.local
                                 : engine::affine::compose(model.nodes[parent].world, node.local);
                require(engine::affine::inverse(node.world).has_value(),
                        "singular or non-finite transform, check parent scales");
                for (size_t i = source->children_count; i > 0; --i)
                    push(source->children[i - 1], index);
            }
            if (!mesh) continue;
            const auto id  = cgltf_mesh_index(data.get(), mesh);
            node.mesh_name = mesh->name ? mesh->name : "Mesh " + std::to_string(id);
            if (!source) node.name = node.mesh_name;
            where += "mesh " + std::to_string(id) + " (" + node.mesh_name + "), ";
            const auto context = where;
            auto& first        = ranges[id];
            if (first == Node::root) {
                require(
                    mesh->primitives_count && mesh->primitives_count <= UINT32_MAX - model.size(),
                    "invalid mesh primitive count");
                first = uint32_t(model.size());
                for (size_t i = 0; i < mesh->primitives_count; ++i) {
                    where            = context + "primitive " + std::to_string(i) + ": ";
                    auto& dst        = model.primitives.emplace_back();
                    const auto& part = mesh->primitives[i];
                    if (materials && part.material) {
                        if (part.material->name)
                            where += std::string("material ") + part.material->name + ": ";
                        read_material(path, *data, images, *part.material, dst);
                    }
                    read_geometry(part, dst);
                }
            }
            node.first = first;
            node.count = uint32_t(mesh->primitives_count);
            // The same mesh can be bound to different skins.
            if (source && source->skin) {
                for (uint32_t i = 0; i < node.count; ++i) {
                    where = context + "primitive " + std::to_string(i) + ": ";
                    require(
                        cgltf_find_accessor(&mesh->primitives[i], cgltf_attribute_type_joints, 0),
                        "skin requires JOINTS_0 and WEIGHTS_0");
                    for (const auto& v : model[node.first + i].geometry.vertices)
                        for (auto joint : v.joints)
                            require(joint < source->skin->joints_count,
                                    "joint index outside skin palette");
                }
            }
        }
        where.clear();
        require(!model.empty(), "selected scene contains no mesh nodes");
    } catch (const std::invalid_argument& problem) {
        if (error) *error = std::string(path) + ": " + where + problem.what();
        return false;
    }
    out = std::move(model);
    return true;
}

bool load_model(const char* path, Model& out, std::string* error, const Catalog* catalog,
                bool materials) {
    if (path && std::filesystem::path(path).extension() == model_extension) {
        std::string ignored;
        return read_cooked(path, out, error ? *error : ignored, materials);
    }
    return import_gltf(path, out, materials, error, catalog);
}

bool load_mesh(const char* path, Geometry& out, std::string* error, const Catalog* catalog) {
    Model model;
    if (!load_model(path, model, error, catalog, false)) return false;
    if (model.single_identity()) {
        out = std::move(model.primitives.front().geometry);
        return true;
    }
    return merge(model, out, error);
}
}  // namespace assets
