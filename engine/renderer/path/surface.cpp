#include "world.h"

namespace engine::trace::detail {
namespace {
const auto srgbTable = []() {
    std::array<float, 256> result{};
    for (unsigned i = 0; i < 256; ++i) {
        const float c = float(i) / 255;
        result[i]     = c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
    }
    return result;
}();
Texel lerp(Texel a, Texel b, float t) {
    return {mix(a.rgb, b.rgb, t), a.alpha + (b.alpha - a.alpha) * t};
}
struct Attributes {
    const Instance& instance;
    const assets::Vertex &a, &b, &c;
    float u, v, w, s, t;
    const Material& mat;
    Attributes(const Hit& h, const assets::Geometry& g, uint32_t base)
        : instance(*h.object),
          a(g.vertices[g.indices[base]]),
          b(g.vertices[g.indices[base + 1]]),
          c(g.vertices[g.indices[base + 2]]),
          u(h.bary.u),
          v(h.bary.v),
          w(1 - u - v),
          mat(instance.material) {
        s = mat.tiling * interpolate(a.uv[0], b.uv[0], c.uv[0]);
        t = mat.tiling * interpolate(a.uv[1], b.uv[1], c.uv[1]);
    }
    explicit Attributes(const Hit& h)
        : Attributes(h, h.object->mesh->geometry, h.object->mesh->triangles[h.triangle].first) {}
    template <class T>
    T interpolate(T x, T y, T z) const {
        return x * w + y * u + z * v;
    }
    Texel map(unsigned slot) const {
        const Map* m = instance.maps[slot];
        return m ? m->sample(s, t) : Texel{one, 1};
    }
    float channel(unsigned i) const {
        return interpolate(float(a.color[i]), float(b.color[i]), float(c.color[i])) / 255.f;
    }
    Vec3 albedo() const {
        auto value = map(0).rgb * mat.tint;
        if (mat.vertex_colors) value = value * Vec3{channel(0), channel(1), channel(2)};
        return value;
    }
    Vec3 normal(Vec3 face, Vec3 e1, Vec3 e2) const {
        if (instance.ray_face_normal) return face;
        const Vec3 local = interpolate(vec(a.normal), vec(b.normal), vec(c.normal));
        const auto& inv  = instance.inverse;
        Vec3 n = unit({dot(affine::column(inv, 0), local), dot(affine::column(inv, 1), local),
                       dot(affine::column(inv, 2), local)},
                      face);
        if (instance.maps[1] && mat.normal_scale != 0) {
            Vec3 tangent = affine::vector(
                instance.world, interpolate(vec(a.tangent), vec(b.tangent), vec(c.tangent)));
            float sign =
                interpolate(a.tangent[3], b.tangent[3], c.tangent[3]) * instance.handedness;
            if (sign == 0) {
                const float x = b.uv[0] - a.uv[0], y = b.uv[1] - a.uv[1], z = c.uv[0] - a.uv[0],
                            w2  = c.uv[1] - a.uv[1];
                const float det = x * w2 - y * z;
                if (det != 0) {
                    tangent = (e1 * w2 - e2 * y) * std::copysign(1.f, det * mat.tiling);
                    sign    = std::copysign(1.f, dot(cross(e1, e2), n) * det);
                }
            }
            tangent = unit(tangent - n * dot(tangent, n));
            if (sign != 0 && length2(tangent) > 0) {
                auto m = map(1).rgb * 2 - one;
                if (instance.maps[1]->xy) m.z = std::sqrt(std::max(0.f, 1 - m.x * m.x - m.y * m.y));
                n = unit(
                    n * m.z + (tangent * m.x + cross(n, tangent) * (sign * m.y)) * mat.normal_scale,
                    n);
            }
        }
        return dot(n, face) < 0 ? -n : n;
    }
};
}  // namespace

Texel Map::sample(float u, float v) const {
    // Vulkan's repeat addressing, texel centers and sRGB-before-filtering.
    if (!std::isfinite(u) || !std::isfinite(v)) return {};
    const float x = (u - std::floor(u)) * width - .5f, y = (v - std::floor(v)) * height - .5f;
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const uint32_t x0 = ix < 0 ? width - 1 : unsigned(ix), y0 = iy < 0 ? height - 1 : unsigned(iy);
    const uint32_t x1 = x0 + 1 == width ? 0 : x0 + 1, y1 = y0 + 1 == height ? 0 : y0 + 1;
    auto read = [&](uint32_t a, uint32_t b) {
        const auto* p = rgba.data() + (size_t(b) * width + a) * 4;
        Vec3 color    = srgb ? Vec3{srgbTable[p[0]], srgbTable[p[1]], srgbTable[p[2]]}
                             : Vec3{p[0] / 255.f, p[1] / 255.f, p[2] / 255.f};
        return Texel{color, p[3] / 255.f};
    };
    return lerp(lerp(read(x0, y0), read(x1, y0), x - ix), lerp(read(x0, y1), read(x1, y1), x - ix),
                y - iy);
}

float coverage(const Hit& h) {
    const auto& alpha = h.object->material.alpha;
    if (alpha.mode == AlphaMode::opaque) return 1;
    const Attributes a(h);
    const float vertex = a.mat.vertex_colors ? a.channel(3) : 1;
    auto quantize     = [](float x) { return x > 1 ? 4095.f / 4094 : std::round(x * 4094) / 4094; };
    const float value = a.map(0).alpha * vertex * quantize(alpha.factor);
    return alpha.mode == AlphaMode::blend ? sat(value) : float(value >= quantize(alpha.cutoff));
}
Vec3 emitted(const Hit& h) {
    const Attributes a(h);
    if (a.mat.unlit) return a.albedo();
    Vec3 result = a.mat.emissive * a.map(4).rgb;
    if (a.mat.emission > 0) result += a.albedo() * a.mat.emission;
    return result;
}
Vec3 world_point(const Hit& h) {
    const auto& t = h.object->mesh->triangles[h.triangle];
    return affine::point(h.object->world, t.a + ((t.b - t.a) * h.bary.u + (t.c - t.a) * h.bary.v));
}
Surface shade(const Hit& h, Vec3 outgoing) {
    const Attributes a(h);
    const auto& tr  = a.instance.world;
    const auto& tri = a.instance.mesh->triangles[h.triangle];
    const auto x = tri.b - tri.a, y = tri.c - tri.a;
    const Vec3 e1 = affine::vector(tr, x), e2 = affine::vector(tr, y);
    auto geometric = unit(cross(e1, e2));
    if (dot(geometric, outgoing) < 0) geometric = -geometric;
    auto n = a.normal(geometric, e1, e2);
    if (dot(n, outgoing) <= 0) n = geometric;
    const auto base = a.albedo(), mr = a.map(2).rgb;
    const float metal = sat(mr.z * a.mat.metallic);
    // Bound the interpolation and world transform error along the geometric
    // normal. Offset along that normal even when a normal map is active.
    const Vec3 size = abs3(tri.a) + abs3(x) + abs3(y);
    Vec3 error      = abs3(affine::origin(tr));
    for (unsigned k = 0; k < 3; ++k)
        error += abs3(affine::column(tr, k)) * get(size, k);
    const float bias = std::max(1.e-7f, dot(error, abs3(geometric)) * 7.2e-7f);
    return {world_point(h),
            geometric,
            n,
            base * (1 - metal),
            mix(one * .04f, base, metal),
            std::clamp(a.mat.roughness * mr.y, .06f, 1.f),
            bias};
}
}  // namespace engine::trace::detail
