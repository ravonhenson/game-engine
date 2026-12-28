#include "island/storage.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <string>
#include <utility>

namespace island {
using namespace engine::terrain;
bool save(const World& world, const std::filesystem::path& file) {
    const auto& terrain = world.terrain();
    const auto settings = terrain.settings();
    const auto& sites   = world.sites();
    const auto water    = world.water();
    auto temp           = file;
    temp +=
        "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    std::ofstream out(temp);
    if (!out) return false;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    out << "island 1\nterrain " << settings.seed << ' ' << settings.relief << ' '
        << settings.frequency << ' ' << settings.erosion << ' ' << water << '\n';
    out << "sites " << sites.size() << '\n';
    for (const auto& s : sites)
        out << s.id << ' ' << int(s.kind) << ' ' << s.x << ' ' << s.z << ' ' << s.radius << ' '
            << s.amount << '\n';
    const auto& edits = terrain.edits();
    out << "offsets " << std::count_if(edits.begin(), edits.end(), [](float h) { return h != 0; })
        << '\n';
    for (int i = 0; i < samples; ++i)
        if (edits[i]) out << i << ' ' << edits[i] << '\n';
    out.close();
    std::error_code error;
    if (out) {
        std::filesystem::rename(temp, file, error);
        if (!error) return true;
    }
    std::filesystem::remove(temp, error);
    return false;
}
bool load(World& world, const std::filesystem::path& file) {
    std::ifstream in(file);
    in.imbue(std::locale::classic());
    Settings s;
    float water;
    std::vector<Site> sites;
    std::string tag;
    int version, count;
    if (!(in >> tag >> version) || tag != "island" || version != 1 ||
        !(in >> tag >> s.seed >> s.relief >> s.frequency >> s.erosion >> water) ||
        tag != "terrain" || !(in >> tag >> count) || tag != "sites" || count < 0 ||
        count > int(World::max_sites))
        return false;
    sites.resize(count);
    for (auto& site : sites) {
        int kind;
        if (!(in >> site.id >> kind >> site.x >> site.z >> site.radius >> site.amount))
            return false;
        site.kind = static_cast<Kind>(kind);
    }
    if (!valid(s) || !(in >> tag >> count) || tag != "offsets" || count < 0 || count > samples)
        return false;
    Grid edits{};
    int previous = -1;
    for (int i = 0; i < count; ++i) {
        int pos;
        float h;
        if (!(in >> pos >> h) || pos <= previous || pos >= samples) return false;
        edits[pos] = h;
        previous   = pos;
    }
    in >> std::ws;
    if (!in.eof() || in.bad()) return false;
    Heightmap terrain(s);
    if (!terrain.set_edits(edits)) return false;
    return world.replace(std::move(terrain), water, std::move(sites));
}

}  // namespace island
