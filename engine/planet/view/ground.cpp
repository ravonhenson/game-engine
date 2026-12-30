#include "ground.h"

#include "engine/parallel.h"
#include "engine/planet_math.h"
#include "engine/viewer.h"

namespace engine::planet {
namespace {
Vec3 narrow(Direction v) {
    return {float(v.x), float(v.y), float(v.z)};
}
}  // namespace

GroundBuilder::GroundBuilder(const Surface& surface)
    : planet_(surface.planet()),
      grid_(surface.grid()),
      surface_(surface),

      peak_(*std::max_element(planet_.water.begin(), planet_.water.end())),
      // Never coarser than the planet's cells, and as fine as the ground underfoot.
      coarsest_(std::max(0, planet_.settings.level - detail)),
      finest_(tile_level(surface.radius(), finest_spacing * (1 << detail))) {}

double GroundBuilder::range(Point eye) const {
    // The farthest visible thing is the highest peak, just showing over the horizon.
    const double radius = surface_.radius(), rise = std::max(2., length(eye) - radius);
    // The tangent length squared is (radius + height)^2 - radius^2. The height
    // squared term matters in orbit, where the eye can be several radii up.
    const auto horizon = [radius](double height) {
        return std::sqrt(height * (2 * radius + height));
    };
    return horizon(rise) + horizon(std::max(0., peak_));
}

GroundBuilder::Choice GroundBuilder::choose(Point eye, double clearance) const {
    Choice chosen;
    const double radius = surface_.radius();
    // Measure to the height of the ground below the viewer, not to sea level.
    const double level = length(eye) - clearance;
    auto visit         = [&](auto& self, Tile tile) -> void {
        const auto [a, b, c] = corners(tile);
        const auto middle    = normalize(a + b + c);
        const double width   = length(a - b) * radius;
        const double reach = std::max({length(a - middle), length(b - middle), length(c - middle)});
        const double away  = length(eye - middle * level) - reach * radius;
        if (tile.level < coarsest_ || (tile.level < finest_ && width > .5 * away)) {
            for (int i = 0; i < 4; ++i)
                self(self, tile.child(i));
            return;
        }
        const int up = std::min<int>(2, tile.level);
        const Tile holder{tile.path >> 2 * up, tile.face, std::uint8_t(tile.level - up)};
        chosen[{tile.level, holder}].push_back(tile);
    };
    for (int face = 0; face < 20; ++face)
        visit(visit, {0, std::uint8_t(face), 0});
    return chosen;
}

GroundBuilder::Piece GroundBuilder::make(Tile tile) const {
    const auto net       = lattice(tile, detail);
    const auto& points   = net.points;
    const double radius  = surface_.radius();
    const auto [a, b, c] = corners(tile);
    const double spacing = length(a - b) / (1 << detail);
    // The finest level leaves nothing out, to match the ground underfoot exactly.
    const double smallest = tile.level == finest_ ? 0 : spacing * radius;
    std::int32_t cell     = grid_.nearest(a);

    Piece piece{.origin = normalize(a + b + c) * radius};
    piece.vertices.reserve(points.size() + net.border.size());
    std::vector<double> natural, still;
    bool flooded = false;
    for (auto p : points) {
        const auto ground    = surface_.sample(p, cell, smallest);
        const double k       = std::sqrt(p.x * p.x + p.z * p.z);
        const Direction east = k > 1e-9 ? Direction{p.z / k, 0, -p.x / k} : Direction{1, 0, 0};
        const auto north     = cross(p, east);
        auto climb           = [&](Direction way) {
            const auto next = normalize(p + way * spacing);
            return float((surface_.sample(next, cell, smallest).height - ground.height) /
                         (spacing * radius));
        };
        piece.vertices.push_back(
            {narrow(p * (radius + ground.height) - piece.origin),
             {float(ground.temperature),
              ground.shelter > 0 ? float(-5000 * ground.shelter) : float(ground.rain) + 2,
              float(ground.shore)},
             climb(east),
             climb(north)});

        flooded |= ground.natural < ground.still;
        natural.push_back(ground.natural), still.push_back(ground.still);
    }
    piece.indices = net.indices;
    // Levels of detail disagree slightly where they meet. Hang a curtain over the gap.
    const auto border = std::uint32_t(net.border.size()),
               hem    = std::uint32_t(piece.vertices.size());
    for (auto i : net.border) {
        auto v     = piece.vertices[i];
        v.position = v.position + narrow(points[i]) * float(-.25 * spacing * radius);
        piece.vertices.push_back(v);
    }
    for (std::uint32_t i = 0; i < border; ++i) {
        const auto j = (i + 1) % border, p = net.border[i], q = net.border[j];
        piece.indices.insert(piece.indices.end(), {p, hem + i, q, q, hem + i, hem + j});
    }
    if (!flooded) return piece;

    for (std::size_t t = 0; t < net.indices.size(); t += 3) {
        const std::uint32_t* corner = &net.indices[t];
        double level                = 0;
        int known                   = 0;
        bool visible                = false;
        for (int i = 0; i < 3; ++i) {
            const auto at = corner[i];
            visible |= natural[at] < still[at];
            if (still[at] > Surface::dry) level += still[at], ++known;
        }
        if (!visible) continue;
        for (int i = 0; i < 3; ++i) {
            // Corners beyond any water take the level of the others.
            const auto at  = corner[i];
            const double h = still[at] > Surface::dry ? still[at] : level / known;
            piece.indices.push_back(std::uint32_t(piece.vertices.size()));
            piece.vertices.push_back({narrow(points[at] * (radius + h) - piece.origin),
                                      {piece.vertices[at].normal.x, 0, float(natural[at] - h)},
                                      GroundPatch::water_mark,
                                      0});
        }
    }
    return piece;
}

std::vector<GroundPatch> GroundBuilder::rivers(Point eye, double clearance, int index, double from,
                                               double to) const {
    if (to <= from) return {};
    const double radius  = surface_.radius();
    const auto here      = surface_.to_grid(normalize(eye));
    const auto start     = grid_.nearest(here);
    const double nearest = Viewer::nearest(clearance);
    std::vector<std::pair<const Stream*, int>> chosen;  // With a number of steps
    for (const auto& stream : surface_.streams()) {
        const double along = length(stream.points[Stream::pieces / 2] - here) * radius;
        if (along < from || along >= to) continue;
        const double away = std::sqrt(along * along + clearance * clearance);
        chosen.emplace_back(&stream, away < 1200 ? 48 : away < 6000 ? 16 : 4);
    }
    std::vector<Ribbon> ribbons(chosen.size());
    share_out(chosen.size(), 8, [&](std::size_t n) {
        const auto [stream, steps] = chosen[n];
        std::int32_t cell          = start;
        ribbons[n].add(
            *stream, planet_.temperature[stream->cell], steps,
            [&](Direction middle, Direction left, double level) {
                const auto center = surface_.from_grid(middle);
                const auto ground = surface_.sample(center, cell);
                const double d    = length(center * (radius + level) - eye);
                // Near the viewer the banks cut the water off. In the distance, where
                // the ground and stored depth are coarser, it lies on top instead.
                double lift = .002 * std::clamp(d - 150, 0., 30'000.) + 1.2e-7 * d * d / nearest;
                if (ground.river > Surface::dry) level = ground.river;
                // End below the surface of a sea or lake.
                if (ground.natural < ground.still) level = ground.still, lift = -.3;
                // Allow for meandering banks nearby. Never inflate the channel with distance.
                left = left * ((1. + .5 * std::clamp(1. - d / 2000., 0., 1.)) / radius);
                std::array<Ribbon::Point, 5> out;
                for (int k = 0; k < 5; ++k) {
                    const auto p =
                        k == 2 ? center
                               : surface_.from_grid(normalize(middle + left * (k / 2. - 1)));

                    // From afar a river is only a line.
                    const double depth = d > 6000 ? 3
                                         : k == 2 ? level - ground.height
                                                  : level - surface_.height(p, cell);
                    out[k]             = {narrow(p * (radius + level + lift) - eye), depth};
                }
                return out;
            });
    });
    // Several small patches upload more smoothly than a large one.
    std::vector<GroundPatch> patches;
    for (const auto& ribbon : ribbons) {
        if (patches.empty() || patches.back().vertices.size() > 6000)
            patches.push_back(
                {.key = {river_level + index, {.path = patches.size()}}, .anchor = eye});
        auto& patch     = patches.back();
        const auto base = std::uint32_t(patch.vertices.size());
        for (auto v : ribbon.vertices)
            v.u += GroundPatch::water_mark, patch.vertices.push_back(v);
        for (auto i : ribbon.indices)
            patch.indices.push_back(base + i);
    }
    return patches;
}

void GroundBuilder::invalidate() {
    const double radius = surface_.radius();
    for (const auto& edit : surface_.changes()) {
        for (int level = coarsest_; level <= finest_; ++level) {
            // Slope samples reach one lattice step outside their tile.
            const double step = 1.3 * radius / (1 << (level + detail));
            for (auto tile : tiles_near(edit.center, edit.reach + step + 3, radius, level))
                pieces_.erase(tile);
        }
        for (auto tile :
             tiles_near(edit.center, edit.reach + 4, radius, tree_level(surface_) - 4)) {
            const auto it = stands_.find(tile);
            if (it == stands_.end()) continue;
            if (!it->second.trees.empty()) removed_.push_back({.key = {GroundPatch::forest, tile}});
            stands_.erase(it);
        }
    }
    // Preserve keys so the next build also removes patches that went out of view.
    for (auto& [key, tiles] : shown_)
        if (std::any_of(tiles.begin(), tiles.end(),
                        [&](Tile tile) { return !pieces_.contains(tile); }))
            tiles.clear();
}

std::vector<GroundPatch> GroundBuilder::build(Point eye, double clearance) {
    auto chosen = choose(eye, clearance);
    std::vector<std::pair<const Tile, Piece>*> missing;
    for (auto& [tile, piece] : pieces_)
        ++piece.unused;
    for (const auto& [key, tiles] : chosen)
        for (auto tile : tiles) {
            const auto [it, added] = pieces_.try_emplace(tile);
            it->second.unused      = 0;
            if (added) missing.push_back(&*it);
        }
    share_out(missing.size(), 8,
              [&](std::size_t i) { missing[i]->second = make(missing[i]->first); });

    std::vector<GroundPatch> changed;
    changed.swap(removed_);
    for (const auto& [key, tiles] : shown_)
        if (!chosen.contains(key)) changed.push_back({.key = key});
    for (const auto& [key, tiles] : chosen) {
        if (const auto it = shown_.find(key); it != shown_.end() && it->second == tiles) continue;
        GroundPatch patch{.key = key, .anchor = pieces_.at(tiles.front()).origin};
        for (auto tile : tiles) {
            const auto& piece = pieces_.at(tile);
            const auto offset = piece.origin - patch.anchor;
            const auto base   = std::uint32_t(patch.vertices.size());
            for (auto v : piece.vertices) {
                v.position = narrow(offset + Direction{v.position.x, v.position.y, v.position.z});
                patch.vertices.push_back(v);
            }
            for (auto i : piece.indices)
                patch.indices.push_back(base + i);
        }
        changed.push_back(std::move(patch));
    }
    shown_ = std::move(chosen);
    std::erase_if(pieces_, [](const auto& entry) { return entry.second.unused > 24; });
    // The shader tapers even the widest rivers away by 12 km. Keep a margin
    // for stream lengths, relief and movement between rebuilds.
    const bool above        = clearance > 18'000;
    const double overlap    = std::max(0., 850 - .3 * clearance);
    const double patience[] = {150 + .15 * clearance, 1000 + .15 * clearance},
                 from[]     = {0, overlap},
                 to[]       = {above ? 0. : 2000., above ? 0. : std::min(18'000., range(eye))};
    for (int i = 0; i < 2; ++i) {
        auto& last        = rivers_from_[i];
        const double rise = clearance / last.clearance;
        const bool level  = (rise > .8 && rise < 1.25) || std::max(clearance, last.clearance) < 100,
                   near   = above || length(eye - last.eye) < patience[i];
        if (level && near && above == last.above) continue;
        auto patches     = rivers(eye, clearance, i, from[i], to[i]);
        const auto count = patches.size();
        // Empty patches take the place of those no longer needed.
        for (auto n = count; n < last.patches; ++n)
            patches.push_back({.key = {river_level + i, {.path = n}}});
        std::move(patches.begin(), patches.end(), std::back_inserter(changed));
        last = {eye, clearance, above, count};
    }
    forest(eye, clearance, changed);
    return changed;
}
}  // namespace engine::planet
