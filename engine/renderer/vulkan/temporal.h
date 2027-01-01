#pragma once
#include <utility>

#include "vulkan/resources.h"

namespace gpu {
// The logical predecessor is the last accepted submission, regardless of the
// frame slot currently being recorded. Only the upload buffer is slot-local.
class MotionHistory {
public:
    VkResult prepare(const Resources& resources, const engine::Camera& camera,
                     const engine::Lighting& lighting, VkExtent2D output, VkExtent2D render,
                     std::span<const engine::Draw> draws, const engine::InstanceScene& scene,
                     uint64_t predecessor);
    // The atlas working set is known only after shadow preparation.
    void finish(const engine::Lighting&, engine::PointLight primary, bool builtin, bool updated);
    void submitted(uint64_t submission);
    TemporalUniforms uniforms{};
    std::vector<MotionWord> words;

private:
    struct Surface {
        engine::Mat4 transform;
        float radiusSquared;
        engine::GeometryId geometry;
        engine::Texture texture;
        MaterialData material;
        bool casts;
        uint64_t revision;
        engine::GeometryId alternate{};
        uint64_t alternateRevision{};
        Surface(const Resources&, const engine::Draw&, engine::EffectId);
        bool matches(const Surface& previous, const engine::Motion& motion) const;
        bool outside(const engine::Frustum& view) const;
    };
    using Index = std::vector<std::pair<uint64_t, uint32_t>>;
    void match(Index& current, const Index& previous);
    std::vector<uint32_t> matches_, modelOffsets_, positionOffsets_, resets_;
    std::vector<uint8_t> retained_;
    // Own the light records. Lighting's spans can be changed in place by
    // the caller immediately after render returns.
    struct Illumination {
        engine::PointLight primary;
        engine::Vec3 sun, radiance, center;
        float environment, exposure, extent, scale;
        bool shadows, cascades, cull;
        engine::GeometryMode geometry;
        engine::LightMode mode;
        engine::LocalShadowSettings local;
        bool operator==(const Illumination&) const = default;
    };
    struct Snapshot {
        uint64_t submission{};
        engine::Camera camera{};
        engine::Mat4 projection{};
        uint32_t joints{}, phase{};
        bool rigidCoverage{}, builtin{}, reference{};
        uint32_t stationary{};
        Illumination light{};
        std::vector<engine::PointLight> points;
        std::vector<engine::SpotLight> spots;
        Index objects, actors;
        std::vector<Surface> draws, models;
        std::vector<engine::Instance> instances;
        std::vector<engine::Mat4> palette;
    } previous_, pending_;
    uint32_t matrices(std::span<const engine::Mat4> src);
    uint32_t positions(std::span<const engine::Vec3> src);
    size_t limit_{};
    bool enabled_{}, sameMaterials_{};
};
}  // namespace gpu
