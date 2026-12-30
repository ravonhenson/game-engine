#include <cmath>
#include <numbers>
#include <set>

#include "engine/parallel.h"
#include "engine/planet_math.h"
#include "ground.h"

namespace engine::planet {
namespace {
Vec3 narrow(Direction v) {
    return {float(v.x), float(v.y), float(v.z)};
}

// Branches and crowns are rings in planet coordinates, batched by tile. UVs
// select bark or foliage and vary the shade from the base to the tips.
struct Model {
    GroundPatch& mesh;
    int detail;
    unsigned state;
    double random() {
        state = state * 1664525u + 1013904223u;
        return double(state >> 8) / 16777216.;
    }
    void shape(Point start, Direction stem, double width, double endWidth, int sides, float kind,
               float tone, bool round = false) {
        const auto axis = normalize(stem);
        const auto x =
            normalize(cross(axis, std::abs(axis.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0}));
        const auto z      = cross(axis, x);
        const auto base   = std::uint32_t(mesh.vertices.size());
        const int rings   = round ? 4 : 2;
        const double spin = random() * 6.28;
        for (int j = 0; j < rings; ++j) {
            const double t    = double(j) / (rings - 1);
            const double span = round ? (j == 0   ? .24
                                         : j == 3 ? .32
                                                  : 1.)
                                      : 1. - t + t * endWidth / width;
            for (int i = 0; i < sides; ++i) {
                const double a   = spin + i * 2 * std::numbers::pi / sides;
                const auto side  = x * std::cos(a) + z * std::sin(a);
                const auto point = start + stem * (t + (kind == 0 ? 0. : (random() - .5) * .14)) +
                                   side * (width * span * (kind == 0 ? 1. : .76 + .46 * random()));
                const auto normal = normalize(side + axis * (round ? 3. * (t - .5) : .15));
                mesh.vertices.push_back({narrow(point), narrow(normal), kind,
                                         tone * float((.68 + .43 * t) * (.84 + .3 * random()))});
                const auto b = base + j * sides + i, c = base + j * sides + (i + 1) % sides;
                if (j)
                    mesh.indices.insert(mesh.indices.end(),
                                        {b - sides, c - sides, b, b, c - sides, c});
                if (i > 0 && i < sides - 1) {
                    if (j == 0) mesh.indices.insert(mesh.indices.end(), {base, c, b});
                    if (j == rings - 1)
                        mesh.indices.insert(mesh.indices.end(), {base + j * sides, b, c});
                }
            }
        }
    }
    void add(const Tree& tree) {
        state         = tree.variation;
        const auto up = normalize(tree.foot), foot = tree.foot - mesh.anchor;
        const auto east =
            normalize(cross(up, std::abs(up.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0}));
        const auto north = cross(up, east);
        const double h = tree.height, r = tree.radius;
        const float kind = 1 + float(tree.kind), tone = float(.76 + .55 * random());
        const bool pine = tree.kind == TreeKind::pine, flat = tree.kind == TreeKind::acacia;
        const bool tropical = tree.kind == TreeKind::tropical;
        const double spread = h *
                              (pine       ? .19
                               : flat     ? .51
                               : tropical ? .31
                                          : .35) *
                              (.83 + .35 * random());
        const double lean   = (random() - .5) * h * .17;
        const int sides     = detail == 2 ? 7 : detail == 1 ? 5 : 4;
        const double buried = detail == 2 ? .6 : 2.;
        shape(foot - up * buried, up * (tree.trunk_height() + buried), r * 1.19, r * .67, sides, 0,
              1);
        if (detail == 2 && !pine) {
            // Buttress roots on tall trees, a short flare at the base of the others.
            for (int i = 0; i < 5; ++i) {
                const double angle = i * 1.257 + random() * .45;
                const auto side    = east * std::cos(angle) + north * std::sin(angle);
                const auto root    = foot + side * (r * (tropical ? 2.45 : 1.65)) - up * .32;
                shape(root, foot + up * (r * (tropical ? 4.2 : 2.6)) - root, r * .87, r * .55, 4, 0,
                      .75f);
            }
        }
        if (pine) {
            const int tiers = detail == 2 ? 6 : detail == 1 ? 3 : 1;
            for (int j = 0; j < tiers; ++j) {
                const double t = double(j) / tiers;
                shape(foot + up * (h * (.17 + .8 * t)),
                      up * (h * std::min(.83 - .8 * t, .24 + .75 / tiers)), spread * (1. - .68 * t),
                      r * .35, sides + detail * 2, kind, tone * float(.74 + .5 * t));
            }
            return;
        }
        const double depth = flat ? .29 : tropical ? .44 : .56;
        if (!detail) {
            shape(foot + up * (h * (1. - depth)), up * (depth * h), spread, spread * .45, 5, kind,
                  tone, true);
            return;
        }
        const double spin = random() * 6.28;
        const int arms    = detail == 2 ? 6 : 3;
        for (int j = 0; j < arms; ++j) {
            const double a  = spin + j * 2.4;
            const auto side = east * std::cos(a) + north * std::sin(a);
            const auto root =
                foot + up * (h * ((tropical ? .45 : .28) + (tropical ? .12 : .25) * random()));
            const auto center =
                foot + east * lean +
                up * (h * (j == 0 ? 1. - depth * .32 : 1. - depth * (.50 + .27 * random()))) +
                side * (j == 0 ? 0. : spread * (.43 + .34 * random()));
            const auto fork = root + (center - root) * .48 + side * (h * .055) +
                              north * ((random() - .5) * spread * .32);
            if (detail == 2) {
                shape(root, fork - root, r * .72, r * .48, 5, 0, .92f);
                shape(fork, center - fork, r * .49, r * .2, 4, 0, 1);
            } else
                shape(root, center - root, r * .65, r * .18, 3, 0, 1);
            const double size = depth * h * (.51 + random() * .31);
            shape(center - up * (size * .5), up * size, spread * (.46 + .18 * random()), 0, sides,
                  kind, tone * float(.84 + .32 * random()), true);
            if (detail == 2) {
                for (int k = 0; k < 2; ++k) {
                    const double angle = a + k * 2.7;
                    const auto twig    = east * std::cos(angle) + north * std::sin(angle);
                    const auto leaf =
                        center + twig * (spread * .42) + up * (size * (random() - .62) * .45);
                    shape(leaf - up * (size * .23), up * (size * .5), spread * .28, 0, 5, kind,
                          tone * float(.8 + .5 * random()), true);
                }
            }
        }
    }
};
}  // namespace

void GroundBuilder::forest(Point eye, double clearance, std::vector<GroundPatch>& changed) {
    const int level = tree_level(surface_) - 4;
    const auto up   = normalize(eye);
    std::set<Tile> keep;
    struct Job {
        Tile tile;
        Stand* stand;
        int detail;
    };
    std::vector<Job> jobs;
    if (clearance < 1500) {
        for (auto tile : tiles_near(up, 1200, surface_.radius(), level)) {
            const auto [a, b, c] = corners(tile);
            const double d       = length(normalize(a + b + c) - up) * surface_.radius();
            const double range   = std::sqrt(d * d + clearance * clearance);
            if (range > 1300) continue;
            keep.insert(tile);
            auto& stand = stands_[tile];
            // Retain the higher detail a little longer on the way out.
            const int detail = range < (stand.detail == 2 ? 206 : 174)   ? 2
                               : range < (stand.detail >= 1 ? 438 : 378) ? 1
                                                                         : 0;
            if (stand.detail != detail) jobs.push_back({tile, &stand, detail});
        }
    }
    for (auto it = stands_.begin(); it != stands_.end();) {
        if (keep.contains(it->first)) {
            ++it;
            continue;
        }
        if (!it->second.trees.empty()) changed.push_back({.key = {GroundPatch::forest, it->first}});
        it = stands_.erase(it);
    }
    std::vector<GroundPatch> built(jobs.size());
    share_out(jobs.size(), 4, [&](std::size_t i) {
        const auto [tile, stand, detail] = jobs[i];
        if (stand->detail < 0) stand->trees = trees(surface_, tile);
        stand->detail = detail;
        if (stand->trees.empty()) return;
        auto& mesh = built[i];
        mesh.key   = {GroundPatch::forest, tile};
        Point center{};
        for (const auto& tree : stand->trees)
            center = center + tree.foot;
        mesh.anchor = center * (1. / stand->trees.size());
        for (const auto& tree : stand->trees)
            mesh.tree_bound = std::max(mesh.tree_bound,
                                       float(length(tree.foot - mesh.anchor) + tree.height * 1.5));
        Model model{mesh, detail, 0};
        for (const auto& tree : stand->trees)
            model.add(tree);
    });
    for (auto& mesh : built)
        if (!mesh.indices.empty()) changed.push_back(std::move(mesh));
}
}  // namespace engine::planet
