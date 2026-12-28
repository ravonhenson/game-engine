#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace assets {
struct Vertex {
    float position[3], normal[3], uv[2], tangent[4];
    std::array<uint16_t, 4> joints{};
    std::array<float, 4> weights{1, 0, 0, 0};
};
struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};
struct Primitive {
    Geometry geometry;
    std::array<std::string, 4> maps;  // base, normal, metallic-roughness, occlusion
    float base[3]{1, 1, 1};
    float metallic = 1, roughness = 1, normalScale = 1, occlusionStrength = 1;
};
bool load_model(const char* path, std::vector<Primitive>& out);
bool load_mesh(const char* path, Geometry& out);
}  // namespace assets
