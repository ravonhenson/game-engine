#pragma once
#include "common.h"

namespace engine::trace::detail {
struct Bounds {
    Vec3 lo{infinity, infinity, infinity}, hi{-infinity, -infinity, -infinity};
    void add(Vec3 p) {
        lo = low(lo, p);
        hi = high(hi, p);
    }
    void add(const Bounds& b) {
        lo = low(lo, b.lo);
        hi = high(hi, b.hi);
    }
    Vec3 center() const { return lo * .5f + hi * .5f; }
    float area() const {
        const auto d = high(hi - lo, {});
        return d.x * d.y + d.y * d.z + d.z * d.x;
    }
};
struct Ray {
    Vec3 origin, direction;
    float tmin = 0;
};
struct Slabs {
    Vec3 origin, inv;
    explicit Slabs(const Ray& r) : origin(r.origin) {
        const auto reciprocal = [](float x) {
            return 1.f / std::copysign(std::max(std::abs(x), 1.e-30f), x);
        };
        inv = {reciprocal(r.direction.x), reciprocal(r.direction.y), reciprocal(r.direction.z)};
    }
    float entryDistance(const Bounds& b, float start, float end) const {
        const Vec3 a = (b.lo - origin) * inv, c = (b.hi - origin) * inv;
        const Vec3 left = low(a, c), right = high(a, c);
        const float lo = std::max(start, peak(left)), hi = std::min(end, -peak(-right));
        return lo <= hi ? lo : infinity;
    }
};

struct Hierarchy {
    struct Node {
        Bounds box;
        // Interior children are consecutive. Leaf references index the ordered payload.
        uint32_t first = 0, count = 0;
    };
    std::vector<Node> nodes;
    // Returns source indices in leaf order. The caller reorders its payload once.
    std::vector<uint32_t> build(std::span<const Bounds> boxes);
    template <class Visitor>
    bool traverse(const Ray& ray, float& closest, const Visitor& visit) const {
        if (nodes.empty()) return false;
        const Slabs slabs(ray);
        if (!(slabs.entryDistance(nodes[0].box, ray.tmin, closest) < closest)) return false;
        struct Entry {
            uint32_t index;
            float entry;
        };
        Entry stack[64];
        unsigned size    = 0;
        uint32_t current = 0;
        for (;;) {
            const auto& node = nodes[current];
            if (node.count) {
                if (visit(node.first, node.count)) return true;
            } else {
                uint32_t a = node.first, b = a + 1;
                float left  = slabs.entryDistance(nodes[a].box, ray.tmin, closest);
                float right = slabs.entryDistance(nodes[b].box, ray.tmin, closest);
                if (right < left) {
                    std::swap(a, b);
                    std::swap(left, right);
                }
                if (left < closest) {
                    if (right < closest) stack[size++] = {b, right};
                    current = a;
                    continue;
                }
            }
            while (size && stack[size - 1].entry >= closest)
                --size;
            if (!size) return false;
            current = stack[--size].index;
        }
    }
};

struct Triangle {
    Vec3 a, b, c;
    uint32_t first;
};
struct Bary {
    float t, u, v;
};
// Shear the ray onto its dominant axis. Shared edges then have identical
// projected endpoints even in neighboring triangles with opposite winding.
struct Projection {
    Vec3 origin;
    uint32_t x, y, z;
    float sx, sy, sz;
    explicit Projection(const Ray& ray) : origin(ray.origin) {
        const auto d = ray.direction, r = abs3(d);
        z = r.x > r.y ? 0 : 1;
        if (r.z > get(r, z)) z = 2;
        x = (z + 1) % 3;
        y = (x + 1) % 3;
        if (get(d, z) < 0) std::swap(x, y);
        sz = 1 / get(d, z);
        sx = get(d, x) * sz;
        sy = get(d, y) * sz;
    }
    bool hit(const Triangle& tri, float start, float end, Bary& result) const {
        const Vec3 a = tri.a - origin, b = tri.b - origin, c = tri.c - origin;
        const float az = get(a, z), bz = get(b, z), cz = get(c, z);
        const float ax = get(a, x) - sx * az, ay = get(a, y) - sy * az;
        const float bx = get(b, x) - sx * bz, by = get(b, y) - sy * bz;
        const float cx = get(c, x) - sx * cz, cy = get(c, y) - sy * cz;
        float u = cx * by - cy * bx, v = ax * cy - ay * cx, w = bx * ay - by * ax;
        if (u == 0 || v == 0 || w == 0) {
            u = float(double(cx) * by - double(cy) * bx);
            v = float(double(ax) * cy - double(ay) * cx);
            w = float(double(bx) * ay - double(by) * ax);
        }
        if ((u < 0 || v < 0 || w < 0) && (u > 0 || v > 0 || w > 0)) return false;
        const float det = u + v + w;
        if (det == 0) return false;
        // Own only one side of an exact edge. Otherwise a rejected stochastic
        // alpha test gets a second chance on the neighboring triangle.
        if (u == 0 || v == 0 || w == 0) {
            const auto owns = [det](float x0, float y0, float x1, float y1) {
                return (y0 < y1 || (y0 == y1 && x0 > x1)) == (det > 0);
            };
            if ((u == 0 && !owns(cx, cy, bx, by)) || (v == 0 && !owns(ax, ay, cx, cy)) ||
                (w == 0 && !owns(bx, by, ax, ay)))
                return false;
        }
        const float t = ((u * az + v * bz + w * cz) * sz) / det;
        if (!(t >= start && t < end)) return false;
        result = {t, v / det, w / det};
        return true;
    }
};
}  // namespace engine::trace::detail
