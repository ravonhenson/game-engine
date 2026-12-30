#include "engine/region.h"

#include <cmath>
#include <numbers>
#include <set>

#include "engine/forest.h"
#include "engine/planet_math.h"

namespace engine::planet {
namespace {
// Trunks share the lifetime and compound body of the ground beneath them.
void trunk(TileMesh& mesh, const Patch& patch, const Tree& tree) {
    const auto up = normalize(tree.foot);
    const auto x = normalize(cross(up, patch.z)) * tree.radius, z = cross(up, x);
    const auto base     = std::uint32_t(mesh.vertices.size());
    const auto root     = patch.local(tree.foot) + mesh.origin * -1;
    constexpr int sides = 8;
    for (int i = 0; i < sides; ++i) {
        const double angle = i * (2 * std::numbers::pi / sides);
        const auto edge    = x * std::cos(angle) + z * std::sin(angle);
        mesh.vertices.push_back(root + patch.turn_local(edge - up * .6));
        mesh.vertices.push_back(root + patch.turn_local(edge + up * tree.trunk_height()));
        const auto a = base + 2 * i, b = base + 2 * ((i + 1) % sides);
        mesh.indices.insert(mesh.indices.end(), {a, b, a + 1, b, b + 1, a + 1});
        if (i > 0 && i < sides - 1)
            mesh.indices.insert(mesh.indices.end(), {base + 1, a + 1, b + 1});
    }
}
}  // namespace
Region::Region(const Surface& surface, const Patch& patch, unsigned tick_rate)
    : surface_(surface),
      patch_(patch),
      level_(tile_level(patch.radius, tile_width)),
      world_({.max_bodies       = 8192,
              .tick_rate        = tick_rate,
              .center           = patch.center(),
              .solid_characters = true}) {}

void Region::support(std::span<const Vec3> points, double meters) {
    std::set<Tile> keep;
    bool changed = false;
    if (revision_ != surface_.revision()) {
        if (revision_ + 1 != surface_.revision()) {
            changed = !ground_.empty();
            ground_.clear();
        } else {
            for (const auto& edit : surface_.changes())
                for (auto tile : tiles_near(edit.center, edit.reach + 3, patch_.radius, level_))
                    if (ground_.erase(tile)) changed = true;
        }
        // Part indices may have changed. Only bodies resident in this hex need refreshing.
        for (auto& entry : blocks_)
            world_.remove(entry.second);
        for (auto& entry : roofs_)
            world_.remove(entry.second);
        blocks_.clear();
        roofs_.clear();
        revision_ = surface_.revision();
    }
    std::set<std::size_t> walls, rocks;
    for (auto p : points) {
        const auto nearby = surface_.nearby(patch_.planet(p), meters);
        walls.insert(nearby.blocks.begin(), nearby.blocks.end());
        rocks.insert(nearby.roofs.begin(), nearby.roofs.end());
        const auto up  = patch_.turn_planet(patch_.up(p));
        const auto add = [&](double distance, auto use) {
            for (auto tile : tiles_near(up, distance, patch_.radius, level_))
                use(tile);
        };
        add(meters, [&](Tile tile) {
            if (ground_.contains(tile)) return;
            auto mesh = surface_.mesh(tile, tile_detail, patch_);
            for (const auto& tree : trees(surface_, tile))
                trunk(mesh, patch_, tree);
            ground_.emplace(
                tile,
                world_.prepare({std::move(mesh.vertices), std::move(mesh.indices)}, mesh.origin));
            changed = true;
        });
        // Dropping ground later than it loads avoids rebuilding tiles at the edge.
        add(meters * 1.5, [&](Tile tile) { keep.insert(tile); });
    }
    for (auto it = ground_.begin(); it != ground_.end();) {
        if (keep.contains(it->first)) {
            ++it;
            continue;
        }
        it      = ground_.erase(it);
        changed = true;
    }
    auto release = [&](auto& bodies, const auto& active) {
        std::erase_if(bodies, [&](auto& entry) {
            if (active.contains(entry.first)) return false;
            world_.remove(entry.second);
            return true;
        });
    };
    release(roofs_, rocks);
    release(blocks_, walls);
    for (auto i : rocks) {
        if (roofs_.contains(i)) continue;
        const auto& rock = surface_.roofs()[i];
        physics::Mesh mesh;
        for (auto v : rock.offsets)
            mesh.vertices.push_back(patch_.turn_local(v));
        mesh.indices = rock.indices;
        roofs_.emplace(i, world_.create(mesh, patch_.local(rock.origin)));
    }
    for (auto i : walls) {
        if (blocks_.contains(i)) continue;
        const auto& block   = surface_.blocks()[i];
        const auto rotation = conjugate(patch_.rotation()) * block.rotation;
        blocks_.emplace(i, world_.create(physics::Box{block.size * .5f},
                                         {.motion = physics::Motion::fixed,
                                          .pose   = {patch_.local(block.center), rotation}}));
    }
    if (!changed) return;
    // One body holds every tile, or feet would catch where two of them meet.
    std::vector<physics::Piece> pieces;
    for (const auto& [tile, piece] : ground_)
        pieces.push_back(piece);
    const auto old = body_;
    body_          = pieces.empty() ? physics::Body{} : world_.create(pieces);
    world_.remove(old);
}
}  // namespace engine::planet
