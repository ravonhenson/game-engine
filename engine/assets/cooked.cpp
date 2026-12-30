#include "assets/cooked.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <type_traits>

namespace assets {
namespace fs = std::filesystem;
namespace {
// Version 2 uses the same tightly packed vertex layout as the graphics pipeline.
// A change here needs a new file version, not an implicit ABI change.
static_assert(std::endian::native == std::endian::little);
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);
static_assert(std::is_trivially_copyable_v<Vertex> && sizeof(Vertex) == 76 &&
              offsetof(Vertex, normal) == 12 && offsetof(Vertex, uv) == 24 &&
              offsetof(Vertex, tangent) == 32 && offsetof(Vertex, joints) == 48 &&
              offsetof(Vertex, weights) == 56 && offsetof(Vertex, color) == 72);
static_assert(map_count == 5);
constexpr uint32_t modelMagic = 0x4c444d45, textureMagic = 0x58455445;  // EMDL, ETEX
constexpr uint32_t maxName = 65536, maxItems = 1u << 20;

void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
uint32_t count(size_t n, uint32_t limit = UINT32_MAX) {
    check(n <= limit, "asset exceeds cooked format limits");
    return uint32_t(n);
}
struct Writer {
    std::ofstream stream;
    explicit Writer(const fs::path& file, uint32_t magic) : stream(file, std::ios::binary) {
        check(stream.good(), "cannot open output for writing");
        number(magic);
        number(cooked_version);
    }
    void blob(const void* data, size_t size) {
        if (size) stream.write(static_cast<const char*>(data), std::streamsize(size));
        check(stream.good(), "could not write cooked asset");
    }
    void number(uint32_t n) { blob(&n, 4); }
    void text(const std::string& s) {
        number(count(s.size(), maxName));
        blob(s.data(), s.size());
    }
    void texture(const TextureData& t) {
        check(t.valid(), "invalid texture payload");
        number(t.width);
        number(t.height);
        number(uint32_t(t.use));
        number(uint32_t(t.encoding));
        number(count(t.bytes.size()));
        blob(t.bytes.data(), t.bytes.size());
    }
};

struct Reader {
    std::ifstream stream;
    size_t remaining{};
    uint32_t version{};
    explicit Reader(const fs::path& path, uint32_t magic)
        : stream(path, std::ios::binary | std::ios::ate) {
        check(stream.good() && stream.tellg() >= 0, "cannot open cooked asset");
        remaining = size_t(stream.tellg());
        stream.seekg(0);
        check(number() == magic, "incorrect cooked file signature");
        version = number();
        check(version >= 2 && version <= cooked_version,
              "unsupported cooked version, recook the source");
    }
    void blob(void* data, size_t size) {
        check(size <= remaining, "truncated cooked file");
        if (size) stream.read(static_cast<char*>(data), std::streamsize(size));
        check(stream.good(), "failed reading cooked file");
        remaining -= size;
    }
    uint32_t number() {
        uint32_t n;
        blob(&n, 4);
        return n;
    }
    std::string text() {
        const auto n = number();
        check(n <= maxName && n <= remaining, "invalid name length");
        std::string s(n, '\0');
        blob(s.data(), n);
        return s;
    }
    TextureData texture(bool pixels = true) {
        TextureData t{number(), number(), TextureUse(number()), Encoding(number())};
        const auto n      = number();
        const auto levels = t.layout();
        check(!levels.empty() && n == levels.back().offset + levels.back().bytes && n <= remaining,
              "invalid texture dimensions, format or mip chain length");
        if (pixels) {
            t.bytes.resize(n);
            blob(t.bytes.data(), n);
        } else {
            stream.seekg(n, std::ios::cur);
            check(stream.good(), "bad texture offset");
            remaining -= n;
        }
        return t;
    }
};

// Check both directions. A malformed in-memory edit must never replace a valid file.
struct SceneCheck {
    std::vector<bool> used;
    std::vector<engine::Mat4> worlds;
    uint64_t draws = 0;
    explicit SceneCheck(size_t parts) : used(parts) {}
    const engine::Mat4& add(const Node& node) {
        check(node.camera.valid(), "invalid perspective camera");
        check(node.light.valid(), "invalid punctual light");
        check(node.parent == Node::root || node.parent < worlds.size(),
              "node parent must precede child");
        check(node.first <= used.size() && node.count <= used.size() - node.first,
              "node refers to unknown primitive");
        draws += node.count;
        check(draws <= maxItems, "too many scene instances");
        std::fill_n(used.begin() + node.first, node.count, true);
        check(
            node.local[3] == 0 && node.local[7] == 0 && node.local[11] == 0 && node.local[15] == 1,
            "invalid affine matrix");
        const auto world = node.parent == Node::root
                               ? node.local
                               : engine::affine::compose(worlds[node.parent], node.local);
        check(engine::affine::inverse(world).has_value(), "invalid or singular node transform");
        return worlds.emplace_back(world);
    }
    void finish() const {
        check(std::ranges::all_of(used, [](bool b) { return b; }),
              "unreferenced mesh in cooked model");
    }
};

void check_geometry(const Geometry& g) {
    check(!g.vertices.empty() && !g.indices.empty() && g.indices.size() % 3 == 0,
          "invalid geometry size");
    auto finite = [](float f) { return std::isfinite(f); };
    for (const auto& v : g.vertices)
        check(std::ranges::all_of(v.position, finite) && std::ranges::all_of(v.normal, finite) &&
                  std::ranges::all_of(v.uv, finite) && std::ranges::all_of(v.tangent, finite) &&
                  std::ranges::all_of(v.weights, finite),
              "non-finite vertex attribute");
    for (auto index : g.indices)
        check(index < g.vertices.size(), "invalid triangle index");
}

void check_material(const float (&factors)[10]) {
    for (size_t i = 0; i < std::size(factors); ++i) {
        const auto x = factors[i];
        check(std::isfinite(x), "non-finite material");
        if (i != 5) check(x >= 0 && (i >= 7 || x <= 1), "material factor outside range");
    }
}

void write_model(Writer& w, const Model& model) {
    check(!model.empty() && !model.nodes.empty(), "empty scene");
    // Assign IDs by encounter order. Pointer values are never serialized.
    std::map<const PreparedImage*, uint32_t> ids;
    std::vector<const PreparedImage*> images;
    for (const auto& p : model)
        for (size_t i = 0; i < map_count; ++i) {
            check(p.maps[i].empty() && !p.embedded[i], "cook material textures before serializing");
            if (auto* image = p.prepared[i].get()) {
                check(image->texture.use == texture_use(i), "texture does not match material slot");
                if (ids.emplace(image, count(images.size() + 1, maxItems)).second)
                    images.push_back(image);
            }
        }
    w.text(model.name);
    w.number(count(model.nodes.size(), maxItems));
    w.number(count(model.size(), maxItems));
    w.number(count(images.size(), maxItems));
    for (const auto* image : images)
        w.texture(image->texture);
    SceneCheck hierarchy(model.size());
    for (const auto& node : model.nodes) {
        hierarchy.add(node);
        w.text(node.name);
        w.text(node.mesh_name);
        w.number(node.parent);
        w.number(node.first);
        w.number(node.count);
        w.blob(node.local.data(), sizeof(node.local));
        const float camera[] = {node.camera.yfov, node.camera.znear, node.camera.zfar};
        w.blob(camera, sizeof(camera));
        w.number(uint32_t(node.light.type));
        if (node.light.type != Light::Type::none) {
            const auto rgb      = node.light.intensity;
            const float light[] = {rgb.x, rgb.y, rgb.z, node.light.range};
            w.blob(light, sizeof(light));
            if (node.light.type == Light::Type::spot) {
                const float angles[] = {node.light.inner, node.light.outer};
                w.blob(angles, sizeof(angles));
            }
        }
    }
    hierarchy.finish();
    for (const auto& p : model) {
        w.text(p.material_name);
        const float factors[] = {p.base[0],     p.base[1],     p.base[2],           p.metallic,
                                 p.roughness,   p.normalScale, p.occlusionStrength, p.emissive[0],
                                 p.emissive[1], p.emissive[2]};
        check_material(factors);
        w.blob(factors, sizeof(factors));
        w.number(p.unlit);
        check(p.alpha.valid(), "invalid material alpha");
        w.number(uint32_t(p.alpha.mode));
        w.blob(&p.alpha.factor, sizeof(float));
        w.blob(&p.alpha.cutoff, sizeof(float));
        for (const auto& image : p.prepared)
            w.number(image ? ids.at(image.get()) : 0);
        const auto& g = p.geometry;
        check_geometry(g);
        w.number(count(g.vertices.size()));
        w.number(count(g.indices.size()));
        w.blob(g.vertices.data(), g.vertices.size() * sizeof(Vertex));
        w.blob(g.indices.data(), g.indices.size() * sizeof(uint32_t));
    }
}
Model read_model(Reader& r, bool materials) {
    Model result;
    result.name      = r.text();
    const auto nodes = r.number(), parts = r.number(), textures = r.number();
    check(nodes && nodes <= maxItems && parts && parts <= maxItems && textures <= maxItems &&
              uint64_t(nodes) * 84 + uint64_t(parts) * 76 + uint64_t(textures) * 20 <= r.remaining,
          "invalid model counts");
    std::vector<std::shared_ptr<const PreparedImage>> images;
    for (uint32_t i = 0; i < textures; ++i) {
        auto image     = std::make_shared<PreparedImage>();
        image->index   = i;
        image->texture = r.texture(materials);
        images.emplace_back(std::move(image));
    }
    SceneCheck hierarchy(parts);
    for (uint32_t i = 0; i < nodes; ++i) {
        auto& node     = result.nodes.emplace_back();
        node.name      = r.text();
        node.mesh_name = r.text();
        node.parent    = r.number();
        node.first     = r.number();
        node.count     = r.number();
        r.blob(node.local.data(), sizeof(node.local));
        if (r.version >= 3) {
            float camera[3];
            r.blob(camera, sizeof(camera));
            node.camera     = {camera[0], camera[1], camera[2]};
            node.light.type = Light::Type(r.number());
            if (node.light.type != Light::Type::none) {
                float light[4];
                r.blob(light, sizeof(light));
                node.light.intensity = {light[0], light[1], light[2]};
                node.light.range     = light[3];
                if (node.light.type == Light::Type::spot) {
                    check(r.version >= 4, "spot light in earlier cooked version");
                    float angles[2];
                    r.blob(angles, sizeof(angles));
                    node.light.inner = angles[0];
                    node.light.outer = angles[1];
                }
            }
        }
        node.world = hierarchy.add(node);
    }
    hierarchy.finish();
    for (uint32_t i = 0; i < parts; ++i) {
        auto& p         = result.primitives.emplace_back();
        p.material_name = r.text();
        float factors[10];
        r.blob(factors, sizeof(factors));
        check_material(factors);
        std::copy_n(factors, 3, p.base);
        p.metallic          = factors[3];
        p.roughness         = factors[4];
        p.normalScale       = factors[5];
        p.occlusionStrength = factors[6];
        std::copy_n(factors + 7, 3, p.emissive);
        const auto unlit = r.number();
        check(unlit <= 1, "invalid shading mode");
        p.unlit = unlit != 0;
        if (r.version >= 3) {
            p.alpha.mode = engine::AlphaMode(r.number());
            r.blob(&p.alpha.factor, sizeof(float));
            r.blob(&p.alpha.cutoff, sizeof(float));
            check(p.alpha.valid(), "invalid material alpha");
        }
        for (size_t slot = 0; slot < map_count; ++slot) {
            const auto id = r.number();
            if (!id) continue;
            check(id <= images.size() && images[id - 1]->texture.use == texture_use(slot),
                  "invalid material image index or color space");
            if (materials) p.prepared[slot] = images[id - 1];
        }
        auto& g             = p.geometry;
        const auto vertices = r.number(), indices = r.number();
        const auto vb = uint64_t(vertices) * sizeof(Vertex), ib = uint64_t(indices) * 4;
        check(vertices && indices && indices % 3 == 0 && vb + ib <= r.remaining,
              "invalid geometry size");
        g.vertices.resize(vertices);
        g.indices.resize(indices);
        r.blob(g.vertices.data(), vb);
        r.blob(g.indices.data(), ib);
        check_geometry(g);
    }
    return result;
}

template <class T>
bool read_file(const fs::path& file, uint32_t magic, T& out, std::string& error, auto read) {
    error.clear();
    try {
        Reader reader(file, magic);
        auto result = read(reader);
        check(reader.remaining == 0, "trailing data in cooked file");
        out = std::move(result);
        return true;
    } catch (const std::exception& e) {
        error = file.string() + ": " + e.what();
        return false;
    }
}
bool write_file(const fs::path& path, uint32_t magic, std::string& error, auto write) {
    error.clear();
    auto temp = path;
    temp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    bool created = false;
    try {
        check(path.extension() == (magic == textureMagic ? texture_extension : model_extension),
              "choose the matching .emodel or .etex output extension");
        if (fs::exists(path)) {
            std::ifstream prior(path, std::ios::binary);
            uint32_t signature = 0;
            prior.read(reinterpret_cast<char*>(&signature), 4);
            check(prior.good() && signature == magic, "refusing to overwrite an unrelated file");
        }
        if (!path.parent_path().empty()) fs::create_directories(path.parent_path());
        check(!fs::exists(temp), "temporary file already exists");
        created = true;
        Writer writer(temp, magic);
        write(writer);
        writer.stream.close();
        check(writer.stream.good(), "could not finish writing cooked asset");
        fs::rename(temp, path);
        return true;
    } catch (const std::exception& e) {
        std::error_code ec;
        if (created) fs::remove(temp, ec);
        error = path.string() + ": " + e.what();
        return false;
    }
}
}  // namespace

bool read_cooked(const fs::path& file, Model& model, std::string& error, bool materials) {
    return read_file(file, modelMagic, model, error,
                     [materials](Reader& r) { return read_model(r, materials); });
}
bool read_cooked(const fs::path& file, TextureData& t, std::string& error) {
    return read_file(file, textureMagic, t, error, [](Reader& r) { return r.texture(); });
}
bool write_cooked(const fs::path& file, const Model& model, std::string& error) {
    return write_file(file, modelMagic, error, [&](Writer& w) { write_model(w, model); });
}
bool write_cooked(const fs::path& file, const TextureData& texture, std::string& error) {
    return write_file(file, textureMagic, error, [&](Writer& w) { w.texture(texture); });
}
}  // namespace assets
