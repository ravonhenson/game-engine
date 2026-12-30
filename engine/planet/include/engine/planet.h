#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

// Whole-planet shape and climate on a grid of hexagonal cells. Ground detail
// between cells, player edits and diggable volumes are layered on top elsewhere.
namespace engine::planet {
// Raise when any generated value changes. Worlds keep the version that built them.
inline constexpr std::uint32_t generator_version = 1;

struct Direction {
    double x{}, y{}, z{};  // Unit length, +Y through the north pole
    bool operator==(const Direction&) const = default;
};

// The hexagonal dual of a subdivided icosahedron, with exactly 12 pentagons.
// Refining appends cells, so an index names the same place at every finer level.
class Grid {
public:
    static constexpr int max_level = 9;
    explicit Grid(int level);
    static constexpr std::int32_t count(int level) { return 10 * (1 << 2 * level) + 2; }

    std::int32_t size() const { return std::int32_t(cells.size()); }
    // Greedy walk over neighbors. A nearby starting cell makes this cheap.
    std::int32_t nearest(Direction direction, std::int32_t start = 0) const;

    std::vector<Direction> cells;
    std::vector<std::array<std::int32_t, 6>> neighbors;  // Unordered, -1 in a pentagon's last slot
    std::vector<std::array<std::int32_t, 2>> parents;    // Edge split to create this cell
    std::vector<double> areas;                           // Fractions of the sphere, totalling one
};

struct Settings {
    std::uint64_t seed = 37;
    double radius      = 100'000;  // meters
    double land        = .4;       // Target share before uplift and erosion move the coast
    std::int32_t level = 8, plates = 16;
    bool operator==(const Settings&) const = default;
};
bool valid(const Settings& settings);

enum class Biome : std::uint8_t {
    ocean,
    sea_ice,
    lake,
    ice,
    tundra,
    boreal,
    grassland,
    forest,
    desert,
    savanna,
    rainforest,
    count
};

// Level disc with a transition of half its radius back to the generated surface.
struct Foundation {
    std::uint64_t id;
    Direction center;
    double radius, elevation;  // Meters
    bool operator==(const Foundation&) const = default;
};
inline constexpr std::size_t max_foundations = 256;

// Solid parts of a building, measured from the pad center along east, up and south.
struct BuildingBlock {
    std::uint64_t foundation;
    double x, y, z, width, height, depth;
    double red, green, blue;
    bool operator==(const BuildingBlock&) const = default;
};
inline constexpr std::size_t max_blocks = 4096;

// Origin is the lip above the underground entrance. Forward is tangent to the planet.
struct Cave {
    Direction center, forward;
    double elevation, length;
    bool operator==(const Cave&) const = default;
};
inline constexpr double cave_reach = 30, cave_limit = 15;
inline constexpr std::size_t max_caves = 64;

// A complete edit transaction is independent of the generated arrays.
struct Edits {
    std::vector<Foundation> foundations;
    std::vector<BuildingBlock> blocks;
    std::vector<Cave> caves;
    std::uint64_t next_foundation       = 1;
    bool operator==(const Edits&) const = default;
};
bool valid_edits(const Edits& edits, double radius);

// One value per grid cell. Heights are meters above sea level.
struct Planet : Edits {
    Settings settings;
    std::uint32_t generator = generator_version;
    std::vector<float> height, water;      // Water surface: sea level, a lake level or the ground
    std::vector<float> temperature;        // Yearly mean, Celsius
    std::vector<float> rain;               // Millimeters per year
    std::vector<float> flow;               // Millions of cubic meters per year leaving the cell
    std::vector<std::int32_t> downstream;  // Next cell toward the sea, or -1 in the sea
    std::vector<std::uint8_t> plate;
    std::vector<Biome> biome;
    bool operator==(const Planet&) const = default;

    bool sea(std::int32_t cell) const { return downstream[cell] < 0; }
};
inline bool valid_edits(const Planet& planet) {
    return valid_edits(planet, planet.settings.radius);
}
// Cells passing at least this much water hold a river, in the units of flow.
inline constexpr float river_flow = 28;

// Called with the finished share, from 0 to 1. Return false to stop early, which
// yields a planet without cells.
using Progress = std::function<bool(double)>;
[[nodiscard]] Planet generate(const Settings& settings, const Grid& grid,
                              const Progress& progress = {});

struct Survey {
    double land{};      // Share of the surface above the sea
    double walkable{};  // Share of steps between neighboring land cells under 45 degrees
    double trapped{};   // Share of land with neither a walkable coast nor a route to one
    float highest{}, deepest{};
};
[[nodiscard]] Survey survey(const Planet& planet, const Grid& grid);

// A saved planet is authoritative. Loading never regenerates it.
[[nodiscard]] std::uint64_t checksum(const Planet& planet);
void save(const Planet& planet, const std::filesystem::path& path);
[[nodiscard]] Planet load(const std::filesystem::path& path);
}  // namespace engine::planet
