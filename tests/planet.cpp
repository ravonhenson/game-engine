#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

#include "engine/interaction.h"
#include "engine/planet_math.h"
#include "engine/surface.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

namespace {
namespace fs = std::filesystem;
struct Scratch {
    fs::path root =
        fs::temp_directory_path() /
        ("planet-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { fs::create_directory(root); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
bool rejects(auto fn) {
    try {
        fn();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}
}  // namespace

int main() {
    using namespace engine::planet;
    const Grid grid(6), coarse(5);
    CHECK(grid.size() == 40962 && grid.size() == Grid::count(6));
    int pentagons = 0;
    double area   = 0;
    for (int i = 0; i < grid.size(); ++i) {
        const auto p = grid.cells[i];
        CHECK(std::abs(p.x * p.x + p.y * p.y + p.z * p.z - 1) < 1e-12);
        CHECK(grid.neighbors[i][4] >= 0);
        pentagons += grid.neighbors[i][5] < 0;
        for (auto j : grid.neighbors[i]) {
            if (j < 0) continue;
            const auto& back = grid.neighbors[j];
            CHECK(std::find(back.begin(), back.end(), i) != back.end());
        }
        area += grid.areas[i];
    }
    CHECK(pentagons == 12 && std::abs(area - 1) < 1e-9);
    // A place keeps its index when the grid is refined.
    for (int i = 0; i < coarse.size(); ++i)
        CHECK(coarse.cells[i].x == grid.cells[i].x && coarse.cells[i].y == grid.cells[i].y &&
              coarse.cells[i].z == grid.cells[i].z);
    for (int i = 0; i < grid.size(); i += 97)
        CHECK(grid.nearest(grid.cells[i], grid.size() - 1 - i) == i);
    CHECK(rejects([] { Grid(-1); }) && rejects([] { Grid(Grid::max_level + 1); }));

    CHECK(valid({}) && !valid({.land = std::nan("")}) && !valid({.radius = 0}) &&
          !valid({.level = 2}) && !valid({.plates = 65}));
    CHECK(rejects([&] { (void)generate({.level = 5}, grid); }));

    for (std::uint64_t seed : {37u, 38u, 4000000000u}) {
        const Settings settings{.seed = seed, .level = 6};
        const auto planet = generate(settings, grid);
        for (int i = 0; i < grid.size(); ++i) {
            CHECK(std::isfinite(planet.height[i]) && std::isfinite(planet.temperature[i]));
            CHECK(planet.rain[i] >= 0 && planet.flow[i] >= 0);
            if (planet.sea(i)) {
                CHECK(planet.height[i] <= 0 && planet.water[i] == 0);
                continue;
            }
            CHECK(planet.water[i] >= planet.height[i]);
            // Water never runs uphill, and every route ends at the sea.
            int cell = i, steps = 0;
            for (; !planet.sea(cell); ++steps) {
                CHECK(steps < grid.size());
                const auto next  = planet.downstream[cell];
                const auto& near = grid.neighbors[cell];
                CHECK(std::find(near.begin(), near.end(), next) != near.end());
                CHECK(planet.water[next] <= planet.water[cell]);
                CHECK(planet.sea(next) || planet.flow[next] >= planet.flow[cell]);
                cell = next;
            }
        }
        const auto s = survey(planet, grid);
        CHECK(s.land > .2 && s.land < .6 && s.highest > 500 && s.highest < 6000);
        CHECK(s.walkable > .95 && s.trapped < .01);
    }

    const Settings settings{.seed = 37, .level = 5};
    const auto planet = generate(settings, coarse);
    CHECK(planet == generate(settings, coarse));
    // Watching progress changes nothing, and declining stops the work.
    double last = 0;
    CHECK(planet == generate(settings, coarse, [&](double share) {
              const bool ordered = share > last && share < 1;
              last               = share;
              return ordered;
          }));
    CHECK(last > .9 && generate(settings, coarse, [](double) { return false; }).height.empty());
    auto other = settings;
    ++other.seed;
    CHECK(planet.height != generate(other, coarse).height);
    // Identical on every platform. Change this together with generator_version.
    const auto sum = checksum(planet);
    if (sum != 0x3c94c2b36214e96u) std::cerr << "checksum 0x" << std::hex << sum << "u\n";
    CHECK(sum == 0x3c94c2b36214e96u);

    const Scratch scratch;
    const auto file = scratch.root / "planet.bin";
    save(planet, file);
    CHECK(load(file) == planet);
    std::string bytes;
    {
        std::ifstream in(file, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    auto damaged = [&](std::string data) {
        const auto path = scratch.root / "damaged.bin";
        std::ofstream(path, std::ios::binary) << data;
        return rejects([&] { (void)load(path); });
    };
    const Surface base(planet, coarse);
    const auto peak =
        std::max_element(planet.height.begin(), planet.height.end()) - planet.height.begin();
    const auto site = base.from_grid(coarse.cells[peak]);
    const auto deep =
        std::min_element(planet.height.begin(), planet.height.end()) - planet.height.begin();
    CHECK(rejects([&] { base.with_foundation(base.from_grid(coarse.cells[deep]), 12); }));
    auto tunnel = base.with_cave(site, {0, 1, 0});
    CHECK(tunnel.height == planet.height && checksum(tunnel) != sum);
    save(tunnel, file);
    const auto reopened = load(file);
    CHECK(reopened == tunnel);
    const Surface rock(reopened, coarse);
    CHECK(rock.roofs().size() == 1 && rejects([&] { rock.with_foundation(site, 12); }));
    CHECK(rejects([&] { rock.with_cave(site, {0, 1, 0}); }));
    CHECK(rejects([&] { base.with_cave(base.from_grid(coarse.cells[deep]), {0, 1, 0}); }));
    const auto inside     = normalize(site + reopened.caves.front().forward * (3 / base.radius()));
    std::int32_t nearCell = 0;
    CHECK(rock.exterior(inside, nearCell) - rock.height(inside, nearCell) > 5.9);
    tunnel.caves.back().length = 16;
    CHECK(rejects([&] { save(tunnel, file); }) && load(file) == reopened);
    tunnel.caves.clear();
    CHECK(tunnel == planet);
    // Span a spatial bin boundary on both sides of the X=0 plane.
    {
        auto live = planet;
        Surface local(live, coarse);
        const auto heights = live.height.data();
        Edits edits;
        for (int i = 0; i < 128; ++i) {
            const auto d  = normalize(Direction{0, 1, (i - 64) * .01});
            const auto id = edits.next_foundation++;
            edits.foundations.push_back({id, d, 12, 40});
            for (int j = 0; j < 16; ++j)
                edits.blocks.push_back({id, double(j - 8), 1, 0, .5, 2, .5, .3, .4, .5});
        }
        local.apply(live, edits);
        CHECK(live.height.data() == heights && local.revision() == 1);
        for (double side : {-1., 1.}) {
            const auto d = normalize(Direction{side * 5 / local.radius(), 1, 0});
            CHECK(local.sample(d, nearCell).foundation == 65);
            CHECK(local.nearby(d * (local.radius() + 40), 20).blocks.size() == 16);
        }
        CHECK(local.nearby({0, -local.radius(), 0}, 2000).blocks.empty());
        edits.blocks.front().foundation = 999;
        CHECK(rejects([&] { local.apply(live, edits); }) && local.revision() == 1);
        CHECK(local.nearby({0, local.radius() + 40, 0}, 20).blocks.size() == 16);
        local.apply(live, {});
        CHECK(live == planet && local.sample({0, 1, 0}, nearCell).foundation == 0);
    }
    // Preview and commit through the same gameplay commands as the globe editor.
    {
        auto live = planet;
        Surface local(live, coarse);
        const auto north  = normalize(level({0, 1, 0}, site));
        const auto ground = local.ground(site);
        const PlacePad place{site, 12};
        const Actor actors[] = {{Target::player, 1, ground + site, .4}};
        CHECK(rejects([&] { plan(local, place, actors); }));
        const auto preview = plan(local, place);
        CHECK(live == planet && local.revision() == 0);
        local.apply(live, preview);
        CHECK(rejects([&] { plan(local, place); }));
        const auto other = normalize(site + north * (90 / local.radius()));
        local.apply(live, plan(local, PlacePad{other, 12}));
        const Build wall{1, {{0, 0, 1.5, 0, 8, 3, .5, .25, .35, .15}}};
        CHECK(rejects([&] { plan(local, wall, actors); }));
        local.apply(live, plan(local, wall));
        const auto from = ground + site * 1.5 - north * 5.;
        const auto hit  = raycast(local, from, north, 6);
        CHECK(hit && hit->id == 1 && hit->kind == Target::building &&
              std::abs(hit->distance - 4.75) < 1e-6);
        CHECK(!raycast(local, from, north, 6, {.buildings = false}));
        CHECK(overlap(local, from, 4.8).size() == 1 && overlap(local, from, 4.7).empty());
        const auto before = checksum(live);
        CHECK(rejects([&] { plan(local, RemovePad{1}); }) && rejects([&] { plan(local, wall); }));
        CHECK(checksum(live) == before);
        local.apply(live, plan(local, RemoveBuilding{1}));
        local.apply(live, plan(local, RemovePad{1}));
        CHECK(live.blocks.empty() && live.foundations.size() == 1 &&
              live.foundations.front().id == 2);
        CHECK(rejects([&] { plan(local, RemovePad{1}); }));
    }
    auto built = base.with_foundation(site, 12);
    CHECK(built.height == planet.height && checksum(built) != sum);
    save(built, file);
    auto restored = load(file);
    CHECK(restored == built);
    {
        const Surface after(restored, coarse);
        std::int32_t hint = 0;
        const auto east   = normalize(cross(site, Direction{0, 1, 0}));
        const auto near   = normalize(site + east * (10 / base.radius()));
        const auto far    = normalize(site + east * (24 / base.radius()));
        CHECK(after.sample(near, hint).foundation == 1);
        CHECK(std::abs(dot(after.ground(near) - base.ground(site), site)) < 1e-7);
        CHECK(after.ground(far) == base.ground(far));
        CHECK(rejects([&] { after.with_foundation(near, 12); }));
    }
    std::ifstream edited(file, std::ios::binary);
    std::string data(std::istreambuf_iterator<char>(edited), {});
    edited.close();
    CHECK(damaged(data.substr(0, data.size() - 1)));
    data.back() ^= 1;
    CHECK(damaged(data));
    built.foundations.front().radius = -1;
    CHECK(rejects([&] { save(built, file); }) && load(file) == restored);
    auto house = restored;
    house.blocks.push_back({1, 0, 1.5, -3, 8, 3, .25, .75, .58, .37});
    save(house, file);
    CHECK(load(file) == house && checksum(house) != checksum(restored));
    const Surface town(house, coarse);
    const auto nearby = normalize(site + reopened.caves.front().forward * (90 / base.radius()));
    auto mixed        = town.with_cave(nearby, {0, 1, 0});
    mixed.caves.back().length = 15;
    save(mixed, file);
    CHECK(load(file) == mixed);
    std::ifstream combined(file, std::ios::binary);
    std::string bytes4(std::istreambuf_iterator<char>(combined), {});
    combined.close();
    CHECK(damaged(bytes4.substr(0, bytes4.size() - 1)));
    bytes4[bytes4.size() - 8] ^= 1;
    CHECK(damaged(bytes4));
    house.blocks.front().foundation = 2;
    CHECK(rejects([&] { save(house, file); }));
    house.blocks.front().foundation = 1;
    house.blocks.front().width      = 48;
    CHECK(rejects([&] { save(house, file); }) && load(file).blocks.front().width == 8);
    restored.foundations.clear();
    save(restored, file);
    const auto cleared = load(file);
    CHECK(cleared == restored);
    const Surface undone(cleared, coarse);
    CHECK(undone.ground(site) == base.ground(site));
    CHECK(undone.with_foundation(site, 12).foundations.front().id == 2);
    auto flipped = bytes;
    flipped[flipped.size() / 2] ^= 1;
    CHECK(damaged(flipped) && damaged(bytes.substr(0, bytes.size() - 1)) && damaged(bytes + '\0') &&
          damaged("") && !damaged(bytes));
    CHECK(rejects([&] { (void)load(scratch.root / "missing.bin"); }));
}
