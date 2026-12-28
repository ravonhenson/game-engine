#include "island/world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace island {
using namespace engine::terrain;
namespace {
constexpr unsigned max_id = 1'000'000;
bool valid_site(const Site& s) {
    return s.id && s.id <= max_id && s.kind >= Kind::spawn && s.kind <= Kind::stone &&
           std::abs(s.x) <= extent && std::abs(s.z) <= extent && s.radius >= Site::min_radius &&
           s.radius <= Site::max_radius && s.amount >= Site::min_amount &&
           s.amount <= Site::max_amount;
}
bool valid_water(float value) {
    return value >= World::min_water && value <= World::max_water;
}
}  // namespace

World::World()
    : sites_{{1, Kind::spawn, -6, 3, 1, 1},      {2, Kind::timber, 4, -2, 2, 12},
             {3, Kind::stone, 5, 6, 1.7f, 9},    {4, Kind::timber, -7, -6, 2.25f, 16},
             {5, Kind::timber, 0, 11, 2.5f, 13}, {6, Kind::stone, 10, -6, 1.4f, 6}} {
    route_ = find_route();
}

PublishedSnapshot World::snapshot() const {
    if (published_ && published_->tick == tick_ && published_->map->revision == revision_)
        return published_;
    auto map = published_ ? published_->map : nullptr;
    if (!map || map->revision != revision_) {
        auto terrain = map && map->terrain_revision == terrain_revision_
                           ? map->terrain
                           : std::make_shared<const Heightmap>(terrain_);
        map = std::make_shared<const Map>(revision_, terrain_revision_, std::move(terrain), water_,
                                          sites_);
    }
    published_ = std::make_shared<const Snapshot>(tick_, std::move(map), courier());
    return published_;
}

const Site* World::find(unsigned id) const {
    auto it = std::ranges::find(sites_, id, &Site::id);
    return it == sites_.end() ? nullptr : &*it;
}

bool World::replace(Heightmap terrain, float water, std::vector<Site> sites) {
    if (!valid_water(water) || sites.size() > max_sites) return false;
    unsigned previous = 0;
    for (const auto& site : sites) {
        if (!valid_site(site) || site.id <= previous) return false;
        previous = site.id;
    }
    terrain_ = std::move(terrain);
    water_   = water;
    sites_   = std::move(sites);
    tick_    = 0;
    terrain_changed();
    return true;
}

void World::terrain_changed() {
    ++terrain_revision_;
    ++revision_;
    route_ = find_route();
}
bool World::generate(Settings settings) {
    if (!valid(settings) || terrain_.settings() == settings) return false;
    terrain_.generate(settings);
    terrain_changed();
    return true;
}
bool World::sculpt(float x, float z, float radius, float amount) {
    if (!terrain_.sculpt(x, z, radius, amount)) return false;
    terrain_changed();
    return true;
}
bool World::set_water(float water) {
    if (!valid_water(water) || water == water_) return false;
    water_ = water;
    ++revision_;
    route_ = find_route();
    return true;
}
std::optional<unsigned> World::place(Kind kind, float x, float z) {
    if (sites_.size() >= max_sites) return {};
    unsigned id = sites_.empty() ? 1 : sites_.back().id + 1;
    if (id > max_id) {
        id = 1;
        while (find(id))
            ++id;
    }
    Site site{id, kind, x, z, Site::placement_radius, kind == Kind::spawn ? 1 : 10};
    if (!valid_site(site)) return {};
    sites_.insert(std::ranges::lower_bound(sites_, id, {}, &Site::id), site);
    ++revision_;
    route_ = find_route();
    return id;
}
bool World::update(const Site& site) {
    auto it = std::ranges::find(sites_, site.id, &Site::id);
    if (it == sites_.end() || *it == site || !valid_site(site)) return false;
    const bool affects_route =
        it->x != site.x || it->z != site.z || it->kind != site.kind || it->radius != site.radius;
    *it = site;
    ++revision_;
    if (affects_route) route_ = find_route();
    return true;
}
bool World::remove(unsigned id) {
    if (!std::erase_if(sites_, [&](const Site& s) { return s.id == id; })) return false;
    ++revision_;
    route_ = find_route();
    return true;
}

std::optional<Vec3> World::courier() const {
    if (route_.size() < 2) return {};
    // Travel 3.5 cells per second. Reduce the integer phase before converting to
    // floating point so long-running simulations keep the same resolution.
    const auto end           = route_.size() - 1;
    constexpr unsigned units = 2 * tick_rate;
    const float phase        = float((tick_ * 7) % (2 * end * units)) / units;
    const float s            = float(end) - std::abs(float(end) - phase);
    const auto i             = std::min(size_t(s), end - 1);
    return route_[i] * (1 - (s - i)) + route_[i + 1] * (s - i);
}

std::vector<Vec3> World::find_route() const {
    const auto spawn = std::ranges::find(sites_, Kind::spawn, &Site::kind);
    if (spawn == sites_.end()) return {};
    auto cell       = [](float p) { return int(std::round((p + extent) / spacing)); };
    const int start = index(cell(spawn->x), cell(spawn->z));
    auto point      = [&](int n) { return terrain_.vertex(n % side, n / side); };
    if (point(start).y <= water_) return {};
    std::array<int, samples> parent;
    parent.fill(-1);
    parent[start] = start;
    std::vector<int> queue{start};
    for (size_t head = 0; head < queue.size(); ++head) {
        const int n  = queue[head];
        const auto p = point(n);
        for (const auto& s : sites_) {
            if (s.kind == Kind::spawn || std::abs(s.x - p.x) > s.radius ||
                std::abs(s.z - p.z) > s.radius)
                continue;
            std::vector<Vec3> path;
            for (int k = n; k != start; k = parent[k])
                path.push_back(point(k));
            path.push_back(point(start));
            std::ranges::reverse(path);
            return path;
        }
        const auto visit = [&](int k) {
            if (parent[k] >= 0) return;
            const auto q = point(k);
            if (q.y <= water_ || std::abs(q.y - p.y) > .6f) return;
            parent[k] = n;
            queue.push_back(k);
        };
        if (n % side) visit(n - 1);
        if (n % side < cells) visit(n + 1);
        if (n >= side) visit(n - side);
        if (n < side * cells) visit(n + side);
    }
    return {};
}
}  // namespace island
