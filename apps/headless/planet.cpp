#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/planet.h"
#include "paint.h"

// Generate a planet, save it and draw maps for review. Images use the platform
// math library freely. Only the planet itself must match between machines.
namespace {
using namespace engine::planet;
using namespace planet_view;
namespace fs = std::filesystem;

class Image {
public:
    Image(int width, int height)
        : width_(width), height_(height), rows_(std::size_t(width * 3 + 1) * height) {}
    void set(int x, int y, Color c) {
        auto* p = &rows_[std::size_t(width_ * 3 + 1) * y + 1 + 3 * x];
        for (double v : {c.r, c.g, c.b})
            *p++ = (unsigned char)(std::clamp(v, 0., 1.) * 255 + .5);
    }
    // An uncompressed PNG needs no image library in headless builds.
    void save(const fs::path& path) const {
        std::string header, data("\x78\x01", 2);
        big(header, width_), big(header, height_);
        header.append("\x08\x02\0\0\0", 5);
        for (std::size_t at = 0; at < rows_.size();) {
            const auto size = std::min<std::size_t>(65535, rows_.size() - at);
            data += char(at + size == rows_.size());
            for (unsigned v : {unsigned(size), ~unsigned(size)})
                data += char(v & 255), data += char(v >> 8 & 255);
            data.append(reinterpret_cast<const char*>(&rows_[at]), size);
            at += size;
        }
        unsigned a = 1, b = 0;
        for (auto byte : rows_)
            a = (a + byte) % 65521, b = (b + a) % 65521;
        big(data, b << 16 | a);
        std::ofstream out(path, std::ios::binary);
        out.write("\x89PNG\r\n\x1a\n", 8);
        chunk(out, "IHDR", header), chunk(out, "IDAT", data), chunk(out, "IEND", {});
        if (!out.flush()) throw std::runtime_error("Cannot write " + path.string());
    }

private:
    static void big(std::string& s, unsigned v) {
        for (int shift = 24; shift >= 0; shift -= 8)
            s += char(v >> shift & 255);
    }
    static void chunk(std::ostream& out, const char* name, const std::string& data) {
        std::string size, crc;
        big(size, unsigned(data.size()));
        const auto body = name + data;
        unsigned c      = ~0u;
        for (unsigned char byte : body) {
            c ^= byte;
            for (int i = 0; i < 8; ++i)
                c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0u);
        }
        big(crc, ~c);
        out << size << body << crc;
    }
    int width_, height_;
    std::vector<unsigned char> rows_;
};

struct Atlas : Paint {
    std::vector<Direction> normals = slopes();

    static double dot(Direction a, Direction b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Direction unit(Direction a) {
        const double k = 1 / std::sqrt(dot(a, a));
        return {a.x * k, a.y * k, a.z * k};
    }
    // Surface normals with relief exaggerated so hills read at map scale.
    std::vector<Direction> slopes() const {
        std::vector<Direction> result(grid.cells.size());
        for (std::int32_t i = 0; i < grid.size(); ++i) {
            const auto p = grid.cells[i];
            const auto g = gradient(i);
            result[i] = unit({p.x - 5 * g.x, p.y - 5 * g.y, p.z - 5 * g.z});
        }
        return result;
    }
    double light(std::int32_t i, Direction sun) const {
        const double v = dot(normals[i], sun);
        return v > .72 ? 1.06 : v > .48 ? .9 : v > .2 ? .7 : .48;  // Toon bands
    }
    void map(const fs::path& path, Layer layer, bool shaded) const {
        constexpr int w = 1600, h = 800;
        Image image(w, h);
        std::int32_t cell = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double lat = std::numbers::pi * (.5 - (y + .5) / h);
                const double lon = 2 * std::numbers::pi * ((x + .5) / w - .5);
                const double c = std::cos(lat), s = std::sin(lat);
                const Direction p{c * std::sin(lon), s, c * std::cos(lon)};
                const Direction east{std::cos(lon), 0, -std::sin(lon)};
                const Direction north{-s * std::sin(lon), c, -s * std::cos(lon)};
                cell = grid.nearest(p, cell);
                // Light every spot from its own northwest, as printed maps do.
                const auto sun = unit({p.x - .6 * east.x + .6 * north.x,
                                       p.y - .6 * east.y + .6 * north.y,
                                       p.z - .6 * east.z + .6 * north.z});
                const auto base = color(layer, cell);
                image.set(x, y, shaded && !planet.sea(cell) ? base * light(cell, sun) : base);
            }
        image.save(path);
    }
    // Two sides of the globe, then each pole from above.
    void globe(const fs::path& path) const {
        constexpr int size = 700;
        Image image(size * 2, size * 2);
        const Direction faces[4][3] = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
                                       {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}},
                                       {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
                                       {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}}};
        for (int view = 0; view < 4; ++view) {
            const auto [r, u, f] = faces[view];
            auto at              = [&](double a, double b, double c) {
                return Direction{r.x * a + u.x * b + f.x * c, r.y * a + u.y * b + f.y * c,
                                 r.z * a + u.z * b + f.z * c};
            };
            const auto sun    = unit(at(-.55, .6, .85));
            std::int32_t cell = grid.nearest(f);
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x) {
                    const double a = ((x + .5) / size * 2 - 1) * 1.06,
                                 b = (1 - (y + .5) / size * 2) * 1.06, d = a * a + b * b;
                    Color c{.02, .025, .06};
                    if (d < 1) {
                        cell = grid.nearest(at(a, b, std::sqrt(1 - d)), cell);
                        c    = world(cell) * light(cell, sun);
                    } else if (d < 1.045) {
                        c = {.35, .7, .85};
                    }
                    image.set(x + view % 2 * size, y + view / 2 * size, c);
                }
        }
        image.save(path);
    }
};
}  // namespace

int main(int argc, char** argv) try {
    Settings settings;
    fs::path folder;
    bool usage = argc % 2 == 0;
    for (int i = 1; !usage && i + 1 < argc; i += 2) {
        const std::string_view name = argv[i];
        const std::string value     = argv[i + 1];
        if (name == "--seed") settings.seed = std::stoull(value);
        else if (name == "--radius") settings.radius = std::stod(value);
        else if (name == "--land") settings.land = std::stod(value);
        else if (name == "--plates") settings.plates = std::stoi(value);
        else if (name == "--level") settings.level = std::stoi(value);
        else if (name == "--out") folder = value;
        else usage = true;
    }
    if (usage || folder.empty() || !valid(settings))
        throw std::invalid_argument(
            "Usage: planet --out FOLDER [--seed N] [--radius METERS] [--land 0.05-0.9] "
            "[--plates 2-64] [--level 3-9]");
    fs::create_directories(folder);
    const auto start = std::chrono::steady_clock::now();
    const Grid grid(settings.level);
    const auto planet = generate(settings, grid);
    const std::chrono::duration<double> time = std::chrono::steady_clock::now() - start;
    save(planet, folder / "planet.bin");
    const Atlas atlas{{planet, grid}};
    atlas.globe(folder / "globe.png");
    atlas.map(folder / "world.png", Layer::world, true);
    atlas.map(folder / "height.png", Layer::height, true);
    atlas.map(folder / "rain.png", Layer::rain, false);
    atlas.map(folder / "rivers.png", Layer::rivers, false);
    atlas.map(folder / "plates.png", Layer::plates, false);

    const auto s = survey(planet, grid);
    std::array<double, std::size_t(Biome::count)> share{};
    for (std::int32_t i = 0; i < grid.size(); ++i)
        share[std::size_t(planet.biome[i])] += 100 * grid.areas[i];
    std::cout << "seed " << settings.seed << ", " << grid.size() << " cells in " << time.count()
              << " s, checksum " << std::hex << checksum(planet) << std::dec << "\nland "
              << 100 * s.land << "%, heights " << s.deepest << " to " << s.highest
              << " m\nwalkable steps " << 100 * s.walkable << "%, trapped land "
              << 100 * s.trapped << "%\n";
    for (std::size_t i = 0; i < share.size(); ++i)
        std::cout << biome_names[i] << ' ' << share[i] << "%  ";
    std::cout << "\nMaps written to " << folder.string() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "planet: " << e.what() << '\n';
    return 1;
}
