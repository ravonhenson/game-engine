#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#include "engine/planet_math.h"
#include "engine/surface.h"

namespace engine::planet {
namespace {
static_assert(std::endian::native == std::endian::little, "planet files are little endian");
constexpr std::array<char, 8> magic{'P', 'L', 'A', 'N', 'E', 'T', '\r', '\n'};
constexpr std::uint32_t original = 1, edited = 2, built = 3, excavated = 4;
static_assert(sizeof(Cave) == 64);
static_assert(sizeof(BuildingBlock) == 80);
std::uint32_t version(const Planet& p) {
    if (!p.caves.empty()) return excavated;
    if (!p.blocks.empty()) return built;
    return p.next_foundation == 1 && p.foundations.empty() ? original : edited;
}
struct EditHeader {
    std::uint32_t surface, count;
    std::uint64_t next;
};
static_assert(sizeof(EditHeader) == 16 && sizeof(Foundation) == 48);
}  // namespace
bool valid_edits(const Edits& p, double radius) {
    if (!p.next_foundation || p.foundations.size() > max_foundations) return false;
    std::uint64_t last = 0;
    for (const auto& pad : p.foundations) {
        if (!(pad.id > last && pad.id < p.next_foundation && pad.radius >= 2 && pad.radius <= 100 &&
              std::abs(dot(pad.center, pad.center) - 1) < 1e-9 && std::abs(pad.elevation) < radius))
            return false;
        for (const auto& other : p.foundations) {
            if (&other == &pad) break;
            if (length(other.center - pad.center) * radius < 1.5 * (other.radius + pad.radius))
                return false;
        }
        last = pad.id;
    }
    if (p.caves.size() > max_caves) return false;
    for (const auto& c : p.caves) {
        if (!(std::abs(dot(c.center, c.center) - 1) < 1e-9 &&
              std::abs(dot(c.forward, c.forward) - 1) < 1e-9 &&
              std::abs(dot(c.center, c.forward)) < 1e-9 && std::abs(c.elevation) < radius &&
              c.length >= 5 && c.length <= cave_limit && std::floor(c.length) == c.length))
            return false;
        for (const auto& f : p.foundations)
            if (length(c.center - f.center) * radius < cave_reach + 1.5 * f.radius) return false;
        for (const auto& other : p.caves) {
            if (&other == &c) break;
            if (length(c.center - other.center) * radius < 2 * cave_reach) return false;
        }
    }
    if (p.blocks.size() > max_blocks) return false;
    for (const auto& b : p.blocks) {
        const auto pad = std::find_if(p.foundations.begin(), p.foundations.end(),
                                      [&](const Foundation& f) { return f.id == b.foundation; });
        if (pad == p.foundations.end()) return false;
        const double x = std::abs(b.x) + b.width * .5, z = std::abs(b.z) + b.depth * .5;
        if (!(b.width >= .01 && b.height >= .01 && b.depth >= .01 &&
              x * x + z * z <= pad->radius * pad->radius && b.y - b.height * .5 >= -1 &&
              b.y + b.height * .5 <= 100 && b.red >= 0 && b.red <= 1 && b.green >= 0 &&
              b.green <= 1 && b.blue >= 0 && b.blue <= 1))
            return false;
    }
    return true;
}
namespace {
template <class Fn>
void edits(const Planet& p, Fn visit) {
    if (version(p) == original) return;
    const EditHeader info{surface_version, std::uint32_t(p.foundations.size()), p.next_foundation};
    visit(&info, sizeof(info));
    if (info.count) visit(p.foundations.data(), sizeof(Foundation) * info.count);
    if (version(p) >= built) {
        const auto count = std::uint32_t(p.blocks.size());
        visit(&count, sizeof(count));
        if (count) visit(p.blocks.data(), sizeof(BuildingBlock) * count);
    }
    if (!p.caves.empty()) {
        const auto count = std::uint32_t(p.caves.size());
        visit(&count, sizeof(count));
        visit(p.caves.data(), sizeof(Cave) * count);
    }
}

struct Header {
    std::array<char, 8> magic;
    std::uint32_t format, generator;
    std::uint64_t seed;
    double radius, land;
    std::int32_t level, plates;
    std::uint64_t checksum;
};
static_assert(sizeof(Header) == 56);

// Visit every array in file order.
template <class P, class Fn>
void arrays(P& p, Fn fn) {
    fn(p.height), fn(p.water), fn(p.temperature), fn(p.rain), fn(p.flow), fn(p.downstream);
    fn(p.plate), fn(p.biome);
}
Header header(const Planet& p) {
    const auto& s = p.settings;
    return {magic, version(p), p.generator, s.seed, s.radius, s.land, s.level, s.plates, 0};
}
struct Hash {
    std::uint64_t value = 0xcbf29ce484222325u;
    void add(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
            value = (value ^ bytes[i]) * 0x100000001b3u;
    }
};
void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(std::string("Cannot load planet: ") + reason);
}
}  // namespace

std::uint64_t checksum(const Planet& planet) {
    Hash hash;
    const auto h = header(planet);
    hash.add(&h, sizeof(h));
    arrays(planet, [&](const auto& v) { hash.add(v.data(), v.size() * sizeof(v[0])); });
    edits(planet, [&](const void* data, std::size_t size) { hash.add(data, size); });
    return hash.value;
}

void save(const Planet& planet, const std::filesystem::path& path) {
    if (!valid_edits(planet)) throw std::runtime_error("Invalid planet edits");
    auto head     = header(planet);
    head.checksum = checksum(planet);
    auto temp     = path;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&head), sizeof(head));
    arrays(planet, [&](const auto& v) {
        out.write(reinterpret_cast<const char*>(v.data()),
                  std::streamsize(v.size() * sizeof(v[0])));
    });
    edits(planet, [&](const void* data, std::size_t size) {
        out.write(static_cast<const char*>(data), std::streamsize(size));
    });
    out.close();
    std::error_code error;
    if (out) {
        // Replace the previous planet only once the new one is complete.
        std::filesystem::rename(temp, path, error);
        if (!error) return;
    }
    std::filesystem::remove(temp, error);
    throw std::runtime_error("Cannot save planet to " + path.string());
}

Planet load(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    Header head{};
    check(bool(in.read(reinterpret_cast<char*>(&head), sizeof(head))), "missing or short file");
    check(head.magic == magic, "not a planet file");
    check(head.format >= original && head.format <= excavated, "unsupported format");
    // Planets from older generators load as they were. Nothing is regenerated.
    check(head.generator >= 1 && head.generator <= generator_version, "made by a newer generator");
    Planet p;
    p.generator = head.generator;
    p.settings  = {head.seed, head.radius, head.land, head.level, head.plates};
    check(valid(p.settings), "invalid settings");
    const auto n = std::size_t(Grid::count(head.level));
    arrays(p, [&](auto& v) {
        v.resize(n);
        in.read(reinterpret_cast<char*>(v.data()), std::streamsize(n * sizeof(v[0])));
    });
    if (head.format >= edited) {
        EditHeader info{};
        check(bool(in.read(reinterpret_cast<char*>(&info), sizeof(info))), "missing edits");
        check(info.surface == surface_version, "unsupported ground version");
        check(info.count <= max_foundations && info.next >= (head.format == excavated ? 1u : 2u),
              "invalid edit header");
        p.next_foundation = info.next;
        p.foundations.resize(info.count);
        if (info.count)
            in.read(reinterpret_cast<char*>(p.foundations.data()),
                    std::streamsize(sizeof(Foundation) * info.count));
        if (head.format >= built) {
            std::uint32_t count{};
            check(bool(in.read(reinterpret_cast<char*>(&count), sizeof(count))) &&
                      (count > 0 || head.format == excavated) && count <= max_blocks,
                  "invalid building count");
            p.blocks.resize(count);
            if (count)
                in.read(reinterpret_cast<char*>(p.blocks.data()),
                        std::streamsize(sizeof(BuildingBlock) * count));
        }
        if (head.format == excavated) {
            std::uint32_t count{};
            check(bool(in.read(reinterpret_cast<char*>(&count), sizeof(count))) && count > 0 &&
                      count <= max_caves,
                  "invalid cave count");
            p.caves.resize(count);
            in.read(reinterpret_cast<char*>(p.caves.data()), std::streamsize(sizeof(Cave) * count));
        }
        check(bool(in) && valid_edits(p), "invalid planet edits");
    }
    check(bool(in) && in.peek() == std::char_traits<char>::eof(), "wrong length");
    check(checksum(p) == head.checksum, "damaged data");
    for (std::size_t i = 0; i < n; ++i)
        check(
            p.downstream[i] >= -1 && p.downstream[i] < std::int32_t(n) && p.biome[i] < Biome::count,
            "invalid cell");
    return p;
}
}  // namespace engine::planet
