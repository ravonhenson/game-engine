#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "assets/texture.h"
#include "engine/affine.h"
#include "engine/alpha.h"
namespace assets {
class Catalog;
struct Vertex {
    float position[3], normal[3], uv[2], tangent[4];
    std::array<uint16_t, 4> joints{};
    std::array<float, 4> weights{1, 0, 0, 0};
    std::array<uint8_t, 4> color{255, 255, 255, 255};
};
struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};
// Encoded bytes outlive the parser and are shared by all uses within a model.
struct EmbeddedImage {
    std::size_t index{};  // glTF image index, scoped to this model
    std::string mime;
    std::vector<uint8_t> bytes;
};
inline constexpr std::array map_names{"base color", "normal", "metallic-roughness", "occlusion",
                                      "emissive"};
inline constexpr auto map_count = map_names.size();
using TexturePaths              = std::array<std::string, map_count>;
using EmbeddedMaps              = std::array<std::shared_ptr<const EmbeddedImage>, map_count>;
struct PreparedImage {
    std::size_t index{};
    TextureData texture;
};
using PreparedMaps = std::array<std::shared_ptr<const PreparedImage>, map_count>;
constexpr TextureUse texture_use(std::size_t slot) {
    return slot == 0 || slot == 4 ? TextureUse::color
           : slot == 1            ? TextureUse::normal
                                  : TextureUse::data;
}
struct Primitive {
    Geometry geometry;
    std::string material_name;
    TexturePaths maps;
    // A slot uses at most one source: file, encoded bytes or ready-to-upload mips.
    EmbeddedMaps embedded{};
    PreparedMaps prepared{};
    float base[3]{1, 1, 1}, emissive[3]{};
    bool unlit{};
    float metallic = 1, roughness = 1, normalScale = 1, occlusionStrength = 1;
    engine::Alpha alpha{};
};
// A zero field of view means the node has no perspective camera. glTF
// allows the far plane to be omitted, in which case zfar is zero.
struct Perspective {
    float yfov{}, znear{}, zfar{};
    bool valid() const {
        if (!yfov) return znear == 0 && zfar == 0;
        return yfov > 0 && yfov < 3.14159265f && znear > 0 && std::isfinite(znear) &&
               (zfar == 0 || (zfar > znear && std::isfinite(zfar)));
    }
};
// Linear RGB intensity, in candela for points and lux for directionals.
struct Light {
    enum class Type : uint32_t { none, point, directional, spot };
    Type type{};
    engine::Vec3 intensity{};
    float range{};
    float inner{}, outer{};
    bool valid() const {
        if (type > Type::spot) return false;
        if (type == Type::spot && !(inner >= 0 && inner < outer && outer <= 1.57079633f))
            return false;
        for (float value : {intensity.x, intensity.y, intensity.z, range})
            if (!std::isfinite(value) || value < 0) return false;
        return true;
    }
};
// Nodes are parent-first. Multiple nodes can refer to the same range of primitives.
struct Node {
    static constexpr uint32_t root = UINT32_MAX;
    std::string name, mesh_name;
    uint32_t parent = root, first = 0, count = 0;
    engine::Mat4 local = engine::affine::identity, world = engine::affine::identity;
    Perspective camera{};
    Light light{};
};
struct Model {
    std::string name;
    std::vector<Node> nodes;
    std::vector<Primitive> primitives;

    // Iteration visits each unique primitive once, in first-use order.
    auto begin() { return primitives.begin(); }
    auto end() { return primitives.end(); }
    auto begin() const { return primitives.begin(); }
    auto end() const { return primitives.end(); }
    auto size() const { return primitives.size(); }
    bool empty() const { return primitives.empty(); }
    const Primitive& front() const { return primitives.front(); }
    const Primitive& back() const { return primitives.back(); }
    const Primitive& operator[](size_t i) const { return primitives[i]; }
    bool single_identity() const;
};

// A failure leaves out unchanged. A catalog also confines external buffers to its root.
bool load_model(const char* path, Model& out, std::string* error = nullptr,
                const Catalog* catalog = nullptr, bool materials = true);
// Flattened imports apply the scene transforms to vertices, normals and tangents.
bool load_model(const char* path, std::vector<Primitive>& out);
bool load_mesh(const char* path, Geometry& out, std::string* error = nullptr,
               const Catalog* catalog = nullptr);
bool merge(const Model& model, Geometry& out, std::string* error = nullptr);
}  // namespace assets
