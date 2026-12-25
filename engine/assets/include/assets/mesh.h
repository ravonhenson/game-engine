#pragma once
#include <cstdint>
#include <vector>
namespace assets {
struct Vertex {
    float position[3], normal[3], uv[2];
};
struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};
bool load_mesh(const char* path, Geometry& out);
}  // namespace assets
