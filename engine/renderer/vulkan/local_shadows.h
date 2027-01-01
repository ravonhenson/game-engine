#pragma once

#include "vulkan/resources.h"

namespace gpu {
// One perspective face. Both the vertex shader and the receiver use these
// exact bases. Cube edges can therefore remap a filter tap into another tile.
struct LocalShadowFace {
    engine::Vec3 origin;
    float nearPlane;
    engine::Vec3 side;
    float tangent;
    engine::Vec3 up;
    float tile;
    engine::Vec3 forward;
    float range;
    bool excludes(const engine::Mat4&, engine::Vec3 center, engine::Vec3 extent) const;
};
struct LocalShadowUniforms {
    static constexpr uint32_t capacity = 64;
    float primary[4];   // Source radius, signed one-based first face, casts, unused.
    float settings[4];  // Tile size, filter, samples, bias in texels.
    LocalShadowFace faces[capacity];
};
static_assert(sizeof(LocalShadowFace) == 64 && sizeof(LocalShadowUniforms) == 4128);

// One shared image ordered by the graph, including read -> write between
// submissions. Only the successful submission makes the planned tiles valid.
class LocalShadows {
public:
    static constexpr uint32_t maxFaces = 24;  // Four dirty point lights, six faces each.
    VkResult prepare(Resources&, const engine::Camera&, engine::PointLight, const engine::Lighting&,
                     std::span<const engine::Draw>, const engine::InstanceScene&);
    void submitted();
    uint32_t count() const { return stats.faces; }
    uint32_t index(uint32_t i) const { return updates_[i]; }
    const LocalShadowFace& face(uint32_t i) const { return uniforms.faces[index(i)]; }
    float address(size_t i) const { return addresses_.empty() ? 0.f : addresses_[i]; }
    bool initialized() const { return pending_.atlas && pending_.atlas == previous_.atlas; }
    const std::shared_ptr<Image>& atlas() const { return pending_.atlas; }
    LocalShadowUniforms uniforms{};
    engine::profile::LocalShadowStats stats{};

private:
    struct Sphere {
        engine::Vec3 center;
        float radius;
        bool operator==(const Sphere&) const = default;
    };
    struct Caster {
        engine::Mat4 transform;
        engine::Mesh mesh;
        uint64_t revision;
        engine::Texture texture{};
        uint32_t coverage{};
        float tiling{};
        Sphere bound{};
        engine::Vec3 position{};
        float yaw{}, scale{};
        uint32_t pose                        = UINT32_MAX;
        bool operator==(const Caster&) const = default;
    };
    struct Projection {
        uint64_t key;
        engine::Vec3 position, axis;
        float range, nearPlane, tangent;
        bool operator==(const Projection&) const = default;
    };
    struct Entry {
        Projection light;
        uint32_t tiles[6]{};
    };
    struct Snapshot {
        std::shared_ptr<Image> atlas;
        std::vector<Entry> lights;
        std::vector<Caster> casters;
        std::vector<engine::Mat4> poses;
        uint32_t joints{};
        bool culled{};
    } pending_, previous_;
    struct Candidate {
        Projection light;
        uint32_t slot, count;
        float importance;
        const Entry* reuse{};
    };
    std::vector<Candidate> candidates_;
    std::vector<uint8_t> poseChanged_;
    std::vector<float> addresses_;
    std::array<uint32_t, maxFaces> updates_{};
    void track(const Resources&, const engine::Camera&, std::span<const engine::Draw>,
               const engine::InstanceScene&);
};
}  // namespace gpu
