#include "engine/interaction.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "engine/planet_math.h"

namespace engine::planet {
namespace {
struct Shape {
    Target kind;
    std::uint64_t id;
    Tile site;
    Point center;
    Direction axis[3];
    Direction half;  // Trunks use x for radius, y for half height. Actors use x for radius.
    Direction local(Direction d) const {
        return {dot(d, axis[0]), dot(d, axis[1]), dot(d, axis[2])};
    }
    Point world(Direction d) const {
        return center + axis[0] * d.x + axis[1] * d.y + axis[2] * d.z;
    }
};

Shape upright(Target kind, std::uint64_t id, Tile site, Point center, Direction up,
              Direction half) {
    const auto east =
        normalize(cross(std::abs(up.y) < .999999 ? Direction{0, 1, 0} : Direction{0, 0, 1}, up));
    return {kind, id, site, center, {east, up, cross(east, up)}, half};
}

template <class Fn>
void candidates(const Surface& s, Point center, double reach, Filter mask,
                std::span<const Actor> actors, Fn visit) {
    if (mask.buildings) {
        for (auto i : s.nearby(center, reach).blocks) {
            const auto& b    = s.blocks()[i];
            const auto id    = s.planet().blocks[i].foundation;
            const auto& pads = s.planet().foundations;
            const auto pad =
                std::lower_bound(pads.begin(), pads.end(), id,
                                 [](const auto& p, auto index) { return p.id < index; });
            visit(upright(Target::building, id, {}, b.center, pad->center,
                          {b.size.x * .5, b.size.y * .5, b.size.z * .5}));
        }
    }
    // A query deep inside the planet cannot touch a surface tree. Avoid projecting it over
    // an unbounded number of sites near the origin.
    if (mask.trees && length(center) > s.radius() * .5) {
        const auto up     = normalize(center);
        const double span = (reach + 2) * s.radius() / (length(center) - reach - 2);
        for (auto tile : tiles_near(up, span, s.radius(), tree_level(s)))
            for (const auto& tree : trees(s, tile)) {
                const auto vertical = normalize(tree.foot);
                const double h      = tree.trunk_height();
                visit(upright(Target::tree, 0, tree.site, tree.foot + vertical * ((h - .6) * .5),
                              vertical, {tree.radius, (h + .6) * .5, tree.radius}));
            }
    }
    for (const auto& a : actors) {
        if (!((mask.players && a.kind == Target::player) ||
              (mask.objects && a.kind == Target::object)))
            continue;
        if (!(a.radius > 0 && std::isfinite(a.radius) && std::isfinite(length(a.center))))
            throw std::invalid_argument("Invalid actor radius");
        visit(
            Shape{a.kind, a.id, {}, a.center, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {a.radius, 0, 0}});
    }
}

Direction closest(const Shape& shape, Point center) {
    auto p       = shape.local(center - shape.center);
    const auto h = shape.half;
    if (shape.kind == Target::building)
        return {std::clamp(p.x, -h.x, h.x), std::clamp(p.y, -h.y, h.y), std::clamp(p.z, -h.z, h.z)};
    if (shape.kind == Target::tree) {
        const double r = std::sqrt(p.x * p.x + p.z * p.z), k = r > h.x ? h.x / r : 1.;
        return {p.x * k, std::clamp(p.y, -h.y, h.y), p.z * k};
    }
    return length(p) > h.x ? normalize(p) * h.x : p;
}

std::optional<double> intersect(const Shape& shape, Point origin, Direction ray, double limit) {
    auto p = shape.local(origin - shape.center), d = shape.local(ray);
    const auto h = shape.half;
    double first = 0, last = limit;
    auto slab = [&](double o, double v, double extent) {
        if (std::abs(v) < 1e-12) return std::abs(o) <= extent;
        const double a = (-extent - o) / v, b = (extent - o) / v;
        first = std::max(first, std::min(a, b));
        last  = std::min(last, std::max(a, b));
        return first <= last;
    };
    if (shape.kind == Target::building) {
        if (!slab(p.x, d.x, h.x) || !slab(p.y, d.y, h.y) || !slab(p.z, d.z, h.z)) return {};
        return first;
    }
    if (shape.kind == Target::tree) {
        if (!slab(p.y, d.y, h.y)) return {};
        p.y = d.y = 0;
    }
    const double a = dot(d, d), b = dot(p, d), c = dot(p, p) - h.x * h.x;
    if (a < 1e-24) {
        if (c > 0) return {};
        return first;
    }
    const double disc = b * b - a * c;
    if (disc < 0) return {};
    first = std::max(first, (-b - std::sqrt(disc)) / a);
    last  = std::min(last, (-b + std::sqrt(disc)) / a);
    if (first > last) return {};
    return first;
}
void range(double meters, Filter filter) {
    if (!(meters >= 0 && std::isfinite(meters)) || (filter.trees && meters > 128))
        throw std::invalid_argument("Invalid query range");
}
}  // namespace

std::optional<Hit> raycast(const Surface& s, Point origin, Direction ray, double meters,
                           Filter mask, std::span<const Actor> actors) {
    range(meters, mask);
    if (!std::isfinite(length(origin))) throw std::invalid_argument("Invalid origin");
    if (!(length(ray) > 0 && std::isfinite(length(ray))))
        throw std::invalid_argument("Invalid ray");
    ray = normalize(ray);
    std::optional<Hit> best;
    candidates(s, origin + ray * (meters * .5), meters * .5, mask, actors, [&](const Shape& shape) {
        const auto t = intersect(shape, origin, ray, meters);
        if (t && (!best || *t < best->distance))
            best = Hit{shape.kind, shape.id, shape.site, origin + ray * *t, *t};
    });
    return best;
}

std::vector<Hit> overlap(const Surface& s, Point center, double radius, Filter mask,
                         std::span<const Actor> actors) {
    range(radius, mask);
    if (!std::isfinite(length(center))) throw std::invalid_argument("Invalid center");
    std::vector<Hit> hits;
    candidates(s, center, radius, mask, actors, [&](const Shape& shape) {
        const auto at         = shape.world(closest(shape, center));
        const double distance = length(at - center);
        if (distance <= radius) hits.push_back({shape.kind, shape.id, shape.site, at, distance});
    });
    return hits;
}

Edits plan(const Surface& s, const Interaction& command, std::span<const Actor> actors) {
    if (const auto* place = std::get_if<PlacePad>(&command)) {
        auto edits      = s.level_pad(place->center, place->radius);
        const auto& pad = edits.foundations.back();
        if (!overlap(s, pad.center * (s.radius() + pad.elevation), pad.radius * 1.5,
                     {false, false, true, true}, actors)
                 .empty())
            throw std::invalid_argument("Player or object in footprint");
        return edits;
    }
    Edits edits       = s.planet();
    const auto* build = std::get_if<Build>(&command);
    const auto* clear = std::get_if<RemoveBuilding>(&command);
    const auto id     = build ? build->pad : clear ? clear->pad : std::get<RemovePad>(command).pad;
    const auto pad    = std::find_if(edits.foundations.begin(), edits.foundations.end(),
                                     [&](const auto& f) { return f.id == id; });
    if (pad == edits.foundations.end()) throw std::invalid_argument("Unknown pad");
    auto attached = [&](const auto& b) { return b.foundation == id; };
    if (clear) {
        if (!std::erase_if(edits.blocks, attached))
            throw std::invalid_argument("No building on pad");
        return edits;
    }
    if (std::any_of(edits.blocks.begin(), edits.blocks.end(), attached))
        throw std::invalid_argument("Remove the building first");
    if (!build) {
        edits.foundations.erase(pad);
        return edits;
    }
    if (build->parts.empty()) throw std::invalid_argument("Empty building");
    for (auto b : build->parts) {
        b.foundation = id;
        edits.blocks.push_back(b);
    }
    if (!valid_edits(edits, s.radius()))
        throw std::invalid_argument("Building does not fit this pad");
    // Validate the occupied volume as well as the footprint. A tall roof may hit an
    // actor far above the pad while a doorway can be safely empty.
    const auto frame = upright(Target::building, id, {},
                               pad->center * (s.radius() + pad->elevation), pad->center, {});
    for (const auto& part : build->parts) {
        auto shape   = frame;
        shape.center = frame.world({part.x, part.y, part.z});
        shape.half   = {part.width * .5, part.height * .5, part.depth * .5};
        for (const auto& actor : actors) {
            if (!(actor.radius > 0 && std::isfinite(actor.radius) &&
                  std::isfinite(length(actor.center))))
                throw std::invalid_argument("Invalid actor bounds");
            if (length(shape.world(closest(shape, actor.center)) - actor.center) <= actor.radius)
                throw std::invalid_argument("Player or object intersects building");
        }
    }
    return edits;
}
}  // namespace engine::planet
