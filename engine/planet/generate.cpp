#include <algorithm>
#include <limits>
#include <queue>
#include <stdexcept>

#include "vector.h"

namespace engine::planet {
namespace {
using Cell  = std::int32_t;
using Field = std::vector<double>;

std::uint64_t mix(std::uint64_t v) {
    v += 0x9e3779b97f4a7c15u;
    v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9u;
    v = (v ^ (v >> 27)) * 0x94d049bb133111ebu;
    return v ^ (v >> 31);
}
double unit(std::uint64_t v) {
    return double(mix(v) >> 11) * 0x1p-53;
}
struct Random {
    std::uint64_t state;
    double next() { return unit(state++); }
    Direction direction() {
        for (;;) {
            const double x = next() * 2 - 1, y = next() * 2 - 1, z = next() * 2 - 1;
            const Direction d{x, y, z};
            const double k = dot(d, d);
            if (k > .01 && k <= 1) return normalize(d);
        }
    }
};
double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}
// One at the center, zero from |x| = 1 outward.
double bump(double x) {
    return smooth(1 - std::abs(x));
}

double noise(Direction p, std::uint64_t seed) {
    const auto i = std::int64_t(std::floor(p.x)), j = std::int64_t(std::floor(p.y)),
               k   = std::int64_t(std::floor(p.z));
    const double u = smooth(p.x - double(i)), v = smooth(p.y - double(j)),
                 w = smooth(p.z - double(k));
    double sum     = 0;
    for (int n = 0; n < 8; ++n) {
        const int a = n & 1, b = n >> 1 & 1, c = n >> 2;
        const auto key = mix(mix(mix(seed + std::uint64_t(i + a)) + std::uint64_t(j + b)) +
                             std::uint64_t(k + c));
        sum += (a ? u : 1 - u) * (b ? v : 1 - v) * (c ? w : 1 - w) * (unit(key) * 2 - 1);
    }
    return sum;
}
double fractal(Direction p, double frequency, int octaves, std::uint64_t seed) {
    double sum = 0, amplitude = 1, total = 0;
    for (int i = 0; i < octaves; ++i) {
        // Offset each octave so lattice planes never line up at the origin.
        const Direction shift{17.3 * i + 5.1, 9.7 * i + 3.3, 13.9 * i + 7.7};
        sum += amplitude * noise(p * frequency + shift, seed + std::uint64_t(i));
        total += amplitude;
        amplitude *= .5;
        frequency *= 2.03;
    }
    return sum / total;
}

struct Entry {
    double key;
    Cell cell;
    // Break ties by index so the visiting order never depends on the library.
    bool operator>(const Entry& o) const { return key != o.key ? key > o.key : cell > o.cell; }
};
using Queue = std::priority_queue<Entry, std::vector<Entry>, std::greater<>>;

struct Builder {
    const Settings& settings;
    const Grid& grid;
    const Cell n                               = grid.size();
    const double radius                        = settings.radius;
    std::vector<std::array<double, 6>> spacing = distances(grid, radius);
    Field height, uplift;
    std::vector<std::uint8_t> plate;

    static std::vector<std::array<double, 6>> distances(const Grid& g, double radius) {
        std::vector<std::array<double, 6>> result(g.cells.size());
        for (std::size_t i = 0; i < result.size(); ++i)
            for (int k = 0; k < 6; ++k)
                if (const auto j = g.neighbors[i][k]; j >= 0)
                    result[i][k] = length(g.cells[i] - g.cells[j]) * radius;
        return result;
    }
    void soften(Field& field, int passes) const {
        Field next(field.size());
        for (int pass = 0; pass < passes; ++pass) {
            for (Cell i = 0; i < n; ++i) {
                double sum = 0;
                int count  = 0;
                for (auto j : grid.neighbors[i])
                    if (j >= 0) sum += field[j], ++count;
                next[i] = .5 * field[i] + .5 * sum / count;
            }
            field.swap(next);
        }
    }

    // Grow plates from random seeds. Uneven growth costs give ragged borders.
    void grow_plates() {
        Random random{mix(settings.seed ^ 0x504c415445u)};
        plate.assign(n, 255);
        Field cost(n, std::numeric_limits<double>::infinity());
        Queue open;
        for (int p = 0; p < settings.plates; ++p) {
            Cell start;
            do
                start = grid.nearest(random.direction());
            while (cost[start] == 0);
            cost[start]  = 0;
            plate[start] = std::uint8_t(p);
            open.push({0, start});
        }
        while (!open.empty()) {
            const auto [key, i] = open.top();
            open.pop();
            if (key > cost[i]) continue;
            for (int k = 0; k < 6; ++k) {
                const auto j = grid.neighbors[i][k];
                if (j < 0) continue;
                const double rough = 1 + 2.6 * fractal(grid.cells[j], 6, 5, settings.seed + 900);
                const double next  = key + spacing[i][k] * std::max(.15, rough);
                if (next >= cost[j]) continue;
                cost[j]  = next;
                plate[j] = plate[i];
                open.push({next, j});
            }
        }
    }

    // Rigid plates rotate about their own poles. Closing speed across each border
    // raises ranges and island arcs, and opening speed leaves rifts and ridges.
    void tectonics() {
        Random random{mix(settings.seed ^ 0x4d4f5645u)};
        std::vector<Direction> spin;
        for (int p = 0; p < settings.plates; ++p) {
            // The seed format draws speed first. Multiplication does not order its operands.
            const double speed = .45 + .55 * random.next();
            spin.push_back(random.direction() * speed);
        }

        Field crust(n);
        for (Cell i = 0; i < n; ++i)
            crust[i] = fractal(grid.cells[i], 1.7, 6, settings.seed + 100);
        auto order     = crust;
        const auto cut = order.begin() + std::ptrdiff_t((1 - settings.land) * (n - 1));
        std::nth_element(order.begin(), cut, order.end());
        const double coast = *cut;
        for (auto& c : crust)
            c -= coast;

        constexpr double km = 1000, reach = 26 * km;
        Field closing(n), across(n), distance(n, std::numeric_limits<double>::infinity());
        std::vector<Cell> source(n, -1);
        std::vector<bool> upper(n);
        Queue open;
        for (Cell i = 0; i < n; ++i) {
            int count = 0;
            for (auto j : grid.neighbors[i]) {
                if (j < 0 || plate[j] == plate[i]) continue;
                const auto drift = cross(spin[plate[i]] - spin[plate[j]], grid.cells[i]);
                closing[i] += dot(drift, normalize(grid.cells[j] - grid.cells[i]));
                across[i] += crust[j];
                upper[i] = plate[i] > plate[j];
                ++count;
            }
            if (!count) continue;
            closing[i] /= count;
            across[i] /= count;
            distance[i] = 0;
            source[i]   = i;
            open.push({0, i});
        }
        while (!open.empty()) {
            const auto [key, i] = open.top();
            open.pop();
            if (key > distance[i] || key > reach) continue;
            for (int k = 0; k < 6; ++k) {
                const auto j = grid.neighbors[i][k];
                if (j < 0 || plate[j] != plate[i] || key + spacing[i][k] >= distance[j]) continue;
                distance[j] = key + spacing[i][k];
                source[j]   = source[i];
                open.push({distance[j], j});
            }
        }

        height.assign(n, 0);
        uplift.assign(n, 0);
        Field floor(n);
        for (Cell i = 0; i < n; ++i) {
            const auto& p  = grid.cells[i];
            const double c = crust[i];
            // Continental shelf, slope and abyssal plain.
            height[i] = c > 0 ? 25 + 160 * smooth(c / .25)
                              : -140 * smooth(-c / .03) - 2300 * smooth((-c - .025) / .13);
            height[i] += 45 * fractal(p, 24, 4, settings.seed + 200);
            // Old, worn highlands inside continents.
            const double old = fractal(p, 5, 4, settings.seed + 300);
            uplift[i]        = smooth(c / .06) * (45 + 330 * smooth((old - .06) / .4));

            if (source[i] < 0) continue;
            const double d = distance[i] / km, speed = closing[source[i]];
            const bool land = c > 0, facing = across[source[i]] > 0;
            const double vary = 1 + .7 * fractal(p, 13, 3, settings.seed + 400);
            if (speed > 0) {
                const double push = std::min(speed, 1.2) * vary;
                if (land && facing)
                    uplift[i] += 760 * push * bump(d / 17);
                else if (land)
                    uplift[i] += 850 * push * bump((d - 5) / 9);
                else if (!facing && upper[source[i]])
                    // Separate volcanoes along the arc rather than one continuous wall.
                    uplift[i] += 1500 * push * bump((d - 4) / 5) *
                                 smooth(.45 + 2.6 * fractal(p, 15, 2, settings.seed + 500));
                else
                    floor[i] -= 1900 * push * bump(d / 5);
            } else {
                const double pull = std::min(-speed, 1.2) * vary;
                if (land)
                    floor[i] -= 420 * pull * bump(d / 6);
                else
                    floor[i] += 900 * pull * bump(d / 16);
            }
        }
        const int passes = settings.level >= 7 ? 6 : 1;
        soften(uplift, passes);
        soften(floor, passes);
        for (Cell i = 0; i < n; ++i)
            height[i] += floor[i];
    }

    std::vector<bool> ocean;
    Field level;                  // Water surface after filling every basin to its outlet
    std::vector<Cell> order, to;  // Visited from the sea inland, and each cell's outlet
    // Barnes et al. priority flood. Every inland cell gets a route to the sea.
    void drain() {
        // Basins cut off from the main ocean are land that may hold a lake.
        std::vector<Cell> group(n, -1), stack;
        Cell largest     = -1;
        std::size_t most = 0;
        for (Cell i = 0; i < n; ++i) {
            if (height[i] > 0 || group[i] >= 0) continue;
            std::size_t size = 0;
            stack.assign(1, i);
            group[i] = i;
            while (!stack.empty()) {
                const auto c = stack.back();
                stack.pop_back();
                ++size;
                for (auto j : grid.neighbors[c])
                    if (j >= 0 && height[j] <= 0 && group[j] < 0) group[j] = i, stack.push_back(j);
            }
            if (size > most) most = size, largest = i;
        }
        if (largest < 0) throw std::runtime_error("generated planet has no ocean");
        ocean.assign(n, false);
        level.assign(n, 0);
        to.assign(n, -1);
        order.clear();
        order.reserve(n);
        std::vector<bool> seen(n);
        Queue open;
        for (Cell i = 0; i < n; ++i)
            if (group[i] == largest) {
                ocean[i] = seen[i] = true;
                for (auto j : grid.neighbors[i])
                    if (j >= 0 && group[j] != largest) {
                        open.push({0, i});
                        break;
                    }
            }
        while (!open.empty()) {
            const auto i = open.top().cell;
            open.pop();
            if (!ocean[i]) order.push_back(i);
            for (auto j : grid.neighbors[i]) {
                if (j < 0 || seen[j]) continue;
                seen[j]  = true;
                level[j] = std::max(height[j], level[i]);
                to[j]    = i;
                open.push({level[j], j});
            }
        }
        // Prefer the steepest descent where there is one. Flats keep the flood's route.
        for (auto i : order) {
            double steepest = 0;
            for (int k = 0; k < 6; ++k) {
                const auto j = grid.neighbors[i][k];
                if (j < 0) continue;
                const double slope = (level[i] - level[j]) / spacing[i][k];
                if (slope > steepest) steepest = slope, to[i] = j;
            }
        }
    }
    double step_length(Cell i) const { return length(grid.cells[i] - grid.cells[to[i]]) * radius; }

    Field rain, temperature;
    // Frost and rockfall wear down ranges that rain barely reaches, as if it were wetter there.
    Field discharge(double weathering = 0) const {
        const double sphere = 4 * 3.14159265358979323846 * radius * radius;
        Field flow(n);
        // Square meters times meters of rain a year.
        for (auto i : order)
            flow[i] = grid.areas[i] * sphere * (rain[i] + weathering) * .001;
        for (auto i = order.rbegin(); i != order.rend(); ++i)
            if (!ocean[to[*i]]) flow[to[*i]] += flow[*i];
        return flow;
    }
    // Uplift against river incision, E = K sqrt(Q) S, solved implicitly from the
    // sea upstream (Braun and Willett). Slopes past the angle of repose collapse.
    void erode(double millions) {
        constexpr double strength = 2.7, repose = .72, silt = 40;
        drain();
        const auto flow = discharge(350);
        std::vector<bool> lake(n);
        for (auto i : order)
            lake[i] = level[i] > height[i];
        for (Cell i = 0; i < n; ++i)
            height[i] += uplift[i] * millions;
        for (auto i : order) {
            // Still water stops a river cutting and slowly fills with its silt.
            if (lake[i]) {
                height[i] = std::max(height[i], std::min(level[i], height[i] + silt * millions));
                continue;
            }
            const auto next = to[i];
            const double below =
                ocean[next] || lake[next] ? std::max(level[next], height[next]) : height[next];
            if (height[i] <= below) continue;
            const double dx = step_length(i);
            const double f  = strength * millions * std::sqrt(flow[i]) / dx;
            height[i]       = std::min((height[i] + f * below) / (1 + f), below + repose * dx);
        }
    }

    // Prevailing winds carry moisture from the sea. Rising air drops it, so
    // windward slopes are wet and the land behind them is dry.
    void climate(const Grid& coarse) {
        const Cell m                           = coarse.size();
        std::vector<std::array<double, 6>> gap = distances(coarse, radius);
        std::vector<std::array<double, 6>> weights(m);
        Field warm(m), wet(m, .5), next(m), fall(m), belt(m), rise(m), ground(m);
        // Air rides over whole ranges, not individual hills.
        for (Cell i = 0; i < m; ++i)
            ground[i] = std::max(0., height[i]);
        for (int pass = 0; pass < 4; ++pass) {
            for (Cell i = 0; i < m; ++i) {
                double sum = 0;
                int count  = 0;
                for (auto j : coarse.neighbors[i])
                    if (j >= 0) sum += ground[j], ++count;
                next[i] = .4 * ground[i] + .6 * sum / count;
            }
            ground.swap(next);
        }
        for (Cell i = 0; i < m; ++i) {
            const auto& p  = coarse.cells[i];
            const double s = p.y, c = std::sqrt(std::max(0., 1 - s * s));
            warm[i] = warmth(p, height[i]);
            // Three circulation cells per hemisphere, as multiple-angle polynomials of latitude.
            const double sin3 = 3 * s - 4 * s * s * s, cos3 = 4 * c * c * c - 3 * c;
            belt[i] = .8 + .5 * (1 - 2 * sin3 * sin3);
            if (c < 1e-6) continue;
            const Direction east = Direction{p.z, 0, -p.x} * (1 / c);
            const auto wind      = east * -cos3 + cross(p, east) * (-.9 * sin3 * cos3);
            double total         = 0;
            for (int k = 0; k < 6; ++k) {
                const auto j = coarse.neighbors[i][k];
                if (j < 0) continue;
                weights[i][k] = std::max(0., -dot(wind, normalize(coarse.cells[j] - p)));
                total += weights[i][k];
            }
            if (total <= 0) continue;
            for (int k = 0; k < 6; ++k) {
                weights[i][k] /= total;
                const auto j = coarse.neighbors[i][k];
                if (j >= 0) rise[i] += weights[i][k] * std::max(0., ground[i] - ground[j]);
            }
        }
        const double cell = gap[0][0] / 1000;  // km
        for (int pass = 0; pass < 260; ++pass) {
            for (Cell i = 0; i < m; ++i) {
                double air = 0, total = 0;
                for (int k = 0; k < 6; ++k)
                    if (const auto j = coarse.neighbors[i][k]; j >= 0)
                        air += weights[i][k] * wet[j], total += weights[i][k];
                if (total <= 0) air = wet[i];
                const double lost = std::min(.7, .011 * cell * belt[i] + .0019 * rise[i]);
                fall[i]           = air * lost;
                air -= fall[i] * .6;  // The rest evaporates again.
                const double hold = std::clamp((warm[i] + 18) / 46, .06, 1.);
                if (height[i] <= 0) air += std::min(.9, .1 * cell) * std::max(0., hold - air);
                next[i] = std::min(air, hold);
            }
            wet.swap(next);
        }
        rain.assign(n, 0);
        for (Cell i = 0; i < m; ++i)
            rain[i] = std::min(5000., fall[i] / cell * 130'000);
        for (Cell i = m; i < n; ++i)
            rain[i] = .5 * (rain[grid.parents[i][0]] + rain[grid.parents[i][1]]);
        soften(rain, 3);
    }
    // Weather systems and currents push the latitude bands around by several degrees.
    double warmth(Direction p, double height) const {
        return 30 - 48 * p.y * p.y - .0085 * std::max(0., height) +
               11 * fractal(p, 3.1, 5, settings.seed + 600);
    }

    static Biome classify(double warm, double rain) {
        if (warm < -9) return Biome::ice;
        if (warm < -1) return Biome::tundra;
        // Warm air dries the ground faster, so hot places need more rain.
        if (rain < 60 + 10 * std::max(0., warm)) return Biome::desert;
        if (warm < 6) return rain < 260 ? Biome::grassland : Biome::boreal;
        if (warm < 20) return rain < 650 ? Biome::grassland : Biome::forest;
        return rain < 1250 ? Biome::savanna : Biome::rainforest;
    }

    Planet build(const Progress& progress) {
        if (progress && !progress(.01)) return {};
        grow_plates();
        if (progress && !progress(.02)) return {};
        tectonics();
        const Grid coarse(std::min(settings.level, 6));
        constexpr int steps = 40;
        for (int step = 0; step < steps; ++step) {
            if (progress && !progress(.05 + .9 * step / steps)) return {};
            if (step % 14 == 0) climate(coarse);
            erode(.1);
        }
        climate(coarse);
        drain();
        const auto flow = discharge();
        Planet out;
        out.settings = settings;
        out.height.resize(n), out.water.resize(n), out.temperature.resize(n), out.rain.resize(n);
        out.flow.resize(n), out.biome.resize(n);
        out.downstream = to;
        out.plate      = plate;
        for (Cell i = 0; i < n; ++i) {
            const double warm  = warmth(grid.cells[i], height[i]);
            out.height[i]      = float(height[i]);
            out.water[i]       = float(level[i]);
            out.temperature[i] = float(warm);
            out.rain[i]        = float(rain[i]);
            out.flow[i]        = float(flow[i] * 1e-6);
            if (ocean[i])
                out.downstream[i] = -1, out.biome[i] = warm < -11 ? Biome::sea_ice : Biome::ocean;
            else
                out.biome[i] = level[i] > height[i] + 1 ? Biome::lake : classify(warm, rain[i]);
        }
        return out;
    }
};
}  // namespace

bool valid(const Settings& s) {
    return s.radius >= 10'000 && s.radius <= 10'000'000 && s.land >= .05 && s.land <= .9 &&
           s.level >= 3 && s.level <= Grid::max_level && s.plates >= 2 && s.plates <= 64;
}

Planet generate(const Settings& settings, const Grid& grid, const Progress& progress) {
    if (!valid(settings) || grid.size() != Grid::count(settings.level))
        throw std::invalid_argument("invalid planet settings");
    return Builder{settings, grid}.build(progress);
}

Survey survey(const Planet& planet, const Grid& grid) {
    Survey s;
    const auto n = grid.size();
    std::vector<bool> reached(n);
    std::vector<Cell> open;
    double steps = 0, easy = 0, stuck = 0;
    auto walkable = [&](Cell a, Cell b) {
        const double run = length(grid.cells[a] - grid.cells[b]) * planet.settings.radius;
        return std::abs(double(planet.water[a]) - planet.water[b]) < run;
    };
    for (Cell i = 0; i < n; ++i) {
        s.highest = std::max(s.highest, planet.height[i]);
        s.deepest = std::min(s.deepest, planet.height[i]);
        if (planet.sea(i)) continue;
        s.land += grid.areas[i];
        for (auto j : grid.neighbors[i]) {
            if (j < 0) continue;
            const bool ok = walkable(i, j);
            if (planet.sea(j)) {
                if (ok && !reached[i]) reached[i] = true, open.push_back(i);
                continue;
            }
            steps += 1;
            easy += ok;
        }
    }
    while (!open.empty()) {
        const auto i = open.back();
        open.pop_back();
        for (auto j : grid.neighbors[i])
            if (j >= 0 && !planet.sea(j) && !reached[j] && walkable(i, j))
                reached[j] = true, open.push_back(j);
    }
    for (Cell i = 0; i < n; ++i)
        if (!planet.sea(i) && !reached[i]) stuck += grid.areas[i];
    s.walkable = steps ? easy / steps : 1;
    s.trapped  = s.land > 0 ? stuck / s.land : 0;
    return s;
}
}  // namespace engine::planet
