#pragma once
#include "bvh.h"

namespace engine::trace::detail {
class Distribution {
public:
    void add(double weight) {
        total_ += weight;
        cdf_.push_back(total_);
    }
    uint32_t choose(float xi) const {
        return uint32_t(std::upper_bound(cdf_.begin(), cdf_.end(), double(xi) * total_) -
                        cdf_.begin());
    }
    float probability(uint32_t i) const {
        return float((cdf_[i] - (i ? cdf_[i - 1] : 0)) / total_);
    }

private:
    double total_{};
    std::vector<double> cdf_;
};

struct Environment {
    assets::SkyMap sky;
    Distribution cells;
    std::vector<float> edge, solid;
    explicit Environment(const assets::Panorama& data);
    Vec3 choose(Sampler& rng, float& pdf) const;
    float pdf(Vec3 d) const;
};
struct Texel {
    Vec3 rgb;
    float alpha;
};
struct Map {
    uint32_t width{}, height{};
    std::vector<uint8_t> rgba;
    bool srgb{}, xy{};
    Texel sample(float u, float v) const;
};
using Maps = std::array<const Map*, assets::map_count>;
struct MeshData {
    assets::Geometry geometry;
    std::vector<Triangle> triangles;
    Hierarchy hierarchy;
    explicit MeshData(assets::Geometry&& input, Stats& stats);
};
constexpr uint32_t none = UINT32_MAX;
struct Instance {
    const MeshData* mesh;
    Mat4 world, inverse;
    Material material;
    Maps maps;
    bool casts;
    float handedness;
    uint32_t draw_index{};
    ObjectId object_id{};
    uint8_t ray_mask     = 0xff;
    bool ray_face_normal = false;
    uint32_t emitter     = none;  // Base of per-triangle light probabilities.
};
// A per-candidate sample makes blended visibility independent of hierarchy order.
struct ProbeQuery {
    uint32_t key{};
    uint8_t mask = 0xff;
};
struct Hit {
    const Instance* object{};
    uint32_t triangle{};
    Bary bary{};
};
struct Surface {
    Vec3 point, geometric, normal, diffuse, f0;
    float roughness, bias;
    Vec3 origin() const { return point + geometric * bias; }
};
float coverage(const Hit& hit);
Vec3 emitted(const Hit& hit);
Surface shade(const Hit& hit, Vec3 outgoing);
Vec3 world_point(const Hit& hit);

struct Emitter {
    uint32_t object, triangle;
    float area;
};
// Delta lights can honor the engine's artistic shadow toggle. For finite
// emitters the light sample and the BSDF sample must see the same surfaces.
enum class Query { closest, deltaShadow, fromLight, visibility, placement };
struct World {
    std::vector<std::unique_ptr<Map>> maps;
    std::vector<MeshData> meshes;
    std::vector<Instance> instances;
    Hierarchy top;
    Environment environment;
    std::vector<Emitter> emitters;
    Distribution lights;
    explicit World(Scene&& scene, Stats& stats);
    bool intersect(const Ray& ray, float distance, Sampler& rng, Hit& hit,
                   Query query = Query::closest, const Hit* target = nullptr,
                   const ProbeQuery* probe = nullptr) const;
    float emitterPdf(const Hit& hit, float distance2, Vec3 wi) const;
};
}  // namespace engine::trace::detail
