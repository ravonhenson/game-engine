#include "engine/landscape.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <map>
#include <numbers>
#include <stdexcept>

#include "engine/planet_math.h"
#include "ground.h"

namespace engine::planet {
struct Landscape::Impl {
    Impl(Engine& engine, const Surface& ground, EffectId first)
        : app(engine), surface(ground), sky(first), builder(ground) {}
    void make_cube() {
        std::vector<SurfaceVertex> vertices;
        std::vector<std::uint32_t> indices;
        // One unit cube for every wall, roof and beam.
        const Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        for (int i = 0; i < 3; ++i)
            for (float side : {-1.f, 1.f}) {
                const auto n = axes[i] * side, u = axes[(i + 1) % 3] * side, v = axes[(i + 2) % 3];
                const auto base = std::uint32_t(vertices.size());
                for (float y : {-1.f, 1.f})
                    for (float x : {-1.f, 1.f})
                        vertices.push_back({(n + u * x + v * y) * .5f, n});
                indices.insert(indices.end(), {base, base + 1, base + 3, base, base + 3, base + 2});
            }
        if (!app.set_mesh(cube, vertices, indices))
            throw std::runtime_error("Cannot upload building geometry");
    }
    ~Impl() {
        if (next.valid()) next.wait();
        if (cube != Mesh{}) app.release_mesh(cube);
        for (auto& entry : roofs)
            app.release_mesh(entry.second.mesh);
        for (auto& [key, patch] : shown)
            app.release_mesh(patch.mesh);
        for (auto& mesh : uploaded)
            app.release_mesh(mesh);
    }
    std::size_t rebuilt = 0;
    void receive(double milliseconds);

    struct Shown {
        Mesh mesh;
        Point anchor;
        float tree_bound;
        ObjectId object = ObjectId::create();
    };
    struct LoadedRoof {
        Cave cave;
        Mesh mesh;
        ObjectId object = ObjectId::create();
    };
    std::map<std::size_t, LoadedRoof> roofs;
    void stream(Point eye);
    Mesh cube{};
    std::vector<ObjectId> blockIds;
    Engine& app;
    const Surface& surface;
    EffectId sky;
    GroundBuilder builder;  // Used by one job at a time
    std::map<GroundPatch::Key, Shown> shown;
    std::vector<GroundPatch> arriving;
    std::vector<Mesh> uploaded;  // One for each arriving patch so far
    Point built_from{};
    double built_for = 1e18, shown_for = 1e18;
    std::future<std::vector<GroundPatch>> next;
};

std::array<EffectProgram, Landscape::effects> Landscape::styles() {
    return {EffectProgram{{}, PLANET_SHADER_DIR "sky.frag.spv"},
            EffectProgram{PLANET_SHADER_DIR "ground.frag.spv", {}}};
}
Landscape::Landscape(Engine& app, const Surface& surface, EffectId first)
    : impl_(std::make_unique<Impl>(app, surface, first)) {}

void Landscape::Impl::stream(Point eye) {
    // The margin avoids repeated uploads when crossing the draw distance.
    const auto active = surface.nearby(eye, 2100);
    if (!active.blocks.empty() && cube == Mesh{}) make_cube();
    if (!active.blocks.empty() && blockIds.empty()) {
        blockIds.reserve(surface.blocks().size());
        for (size_t i = 0; i < surface.blocks().size(); ++i)
            blockIds.push_back(ObjectId::create());
    }
    if (active.blocks.empty() && cube != Mesh{}) app.release_mesh(cube);
    std::erase_if(roofs, [&](auto& entry) {
        const auto id = entry.first;
        if (std::find(active.roofs.begin(), active.roofs.end(), id) != active.roofs.end() &&
            surface.planet().caves[id] == entry.second.cave)
            return false;
        auto mesh = entry.second.mesh;
        app.release_mesh(mesh);
        return true;
    });
    for (auto id : active.roofs) {
        if (roofs.contains(id)) continue;
        const auto& rock = surface.roofs()[id];
        std::vector<SurfaceVertex> vertices;
        std::vector<std::uint32_t> indices;
        for (std::size_t i = 0; i < rock.indices.size(); i += 3) {
            const auto a = rock.offsets[rock.indices[i]], b = rock.offsets[rock.indices[i + 1]],
                       c = rock.offsets[rock.indices[i + 2]];
            const auto n = normalize(cross(b - a, c - a));
            for (auto v : {a, b, c}) {
                indices.push_back(std::uint32_t(vertices.size()));
                vertices.push_back({{float(v.x), float(v.y), float(v.z)},
                                    {float(n.x), float(n.y), float(n.z)},
                                    float(dot(v, rock.forward)),
                                    float(dot(v, normalize(rock.origin)))});
            }
        }
        Mesh mesh{};
        if (!app.set_mesh(mesh, vertices, indices))
            throw std::runtime_error("Cannot upload cave geometry");

        roofs.emplace(id, LoadedRoof{surface.planet().caves[id], mesh});
    }
}

void Landscape::apply(Surface& surface, Planet& owner, Edits edits, const Viewer& viewer) {
    auto& my = *impl_;
    if (&surface != &my.surface) throw std::invalid_argument("Wrong landscape surface");
    if (my.next.valid()) my.arriving = my.next.get();
    my.receive(1e9);
    surface.apply(owner, std::move(edits));
    my.blockIds.clear();
    my.rebuilt = 0;
    if (surface.changes().empty()) {
        my.stream(viewer.position);
        return;
    }
    my.builder.invalidate();
    settle(viewer);
}
Landscape::EditStats Landscape::edit_stats() const {
    const auto& my       = *impl_;
    std::size_t resident = 0;
    for (const auto& entry : my.shown)
        if (entry.first.first <= Tile::max_level) ++resident;
    return {my.rebuilt, resident, my.roofs.size()};
}
Landscape::~Landscape() = default;
bool Landscape::ready() const {
    return !impl_->shown.empty();
}
double Landscape::detail() const {
    return impl_->shown_for;
}

// Uploads what is waiting for about this long, then shows it all at once.
void Landscape::Impl::receive(double milliseconds) {
    const auto start = std::chrono::steady_clock::now();
    bool rest        = false;
    if (arriving.empty()) return;
    while (uploaded.size() < arriving.size()) {
        const auto& patch = arriving[uploaded.size()];
        Mesh mesh;
        if (!patch.indices.empty()) {
            const std::chrono::duration<double, std::milli> spent =
                std::chrono::steady_clock::now() - start;
            if (rest && spent.count() > milliseconds) return;
            rest = true;
            if (!app.set_mesh(mesh, patch.vertices, patch.indices))
                throw std::runtime_error("Cannot upload the ground");
        }
        uploaded.push_back(mesh);
    }
    for (std::size_t i = 0; i < arriving.size(); ++i) {
        const auto& patch = arriving[i];
        if (const auto it = shown.find(patch.key); it != shown.end()) {
            app.release_mesh(it->second.mesh);
            shown.erase(it);
        }
        if (!patch.indices.empty())
            shown.emplace(patch.key, Shown{uploaded[i], patch.anchor, patch.tree_bound});
    }
    arriving.clear();
    uploaded.clear();
    shown_for = built_for;
}

void Landscape::follow(const Viewer& viewer, Pace pace) {
    impl_->stream(viewer.position);
    auto& my = *impl_;
    if (my.next.valid() && my.next.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        my.arriving = my.next.get();
        if (my.arriving.empty()) my.shown_for = my.built_for;
    }
    // Budget CPU mesh preparation. The renderer batches copies into the next frame.
    my.receive(pace.milliseconds);
    if (my.next.valid() || !my.arriving.empty()) return;
    // On the way down, prepare the ground for where the viewer will be by then.
    const double above =
        std::max(std::min(viewer.clearance, 2.), viewer.clearance * std::min(1., pace.lead));
    const auto at      = viewer.position - viewer.up * (viewer.clearance - above);
    const double moved = length(at - my.built_from);
    if (moved < std::max(8., .12 * std::min(above, my.built_for))) return;
    my.built_from = at;
    my.built_for  = above;
    my.next =
        std::async(std::launch::async, [&my, at, above] { return my.builder.build(at, above); });
}
void Landscape::settle(const Viewer& viewer) {
    impl_->stream(viewer.position);
    auto& my = *impl_;
    my.receive(1e9);
    if (my.next.valid()) my.arriving = my.next.get(), my.receive(1e9);
    my.built_from = viewer.position;
    my.built_for  = viewer.clearance;
    my.arriving   = my.builder.build(viewer.position, viewer.clearance);
    my.rebuilt    = 0;
    for (const auto& patch : my.arriving)
        if (patch.key.first <= Tile::max_level && !patch.indices.empty()) ++my.rebuilt;
    my.receive(1e9);
    my.shown_for = my.built_for;
}

Landscape::Frame Landscape::frame(const Viewer& viewer, Direction sun, bool clouds,
                                  double cloud_seconds, double water_seconds,
                                  const Viewer* origin) const {
    const double radius = impl_->surface.radius();
    const auto& p       = viewer.position;
    const double high   = length(p) - radius;
    // From the haze on the ground to the darkness of space.
    const double space = fade(high, 4000, 60'000);
    Frame frame{.camera = viewer.camera(radius)};
    const Viewer& basis = origin ? *origin : viewer;
    if (origin) {
        const auto look       = viewer.turn_planet(camera_basis(0, viewer.pitch).forward);
        const auto dir        = basis.turn_view(look);
        frame.camera.position = basis.to_view(p);
        frame.camera.yaw      = std::atan2(dir.x, -dir.z);
        frame.camera.pitch    = std::atan2(dir.y, std::hypot(dir.x, dir.z));
    }
    auto& light              = frame.lighting;
    light.shadows            = viewer.clearance < 150;
    light.shadow_extent      = 110;
    light.shadow_center      = frame.camera.position + Vec3{0, 2, 0};
    light.effect             = impl_->sky;
    light.resolve_confidence = true;
    light.sun_direction      = basis.turn_view(sun);
    const auto &r = basis.right, &u = basis.up, &b = basis.back;
    light.parameters[0] = {float(r.x), float(u.x), float(b.x), float(space)};
    light.parameters[1] = {float(r.y), float(u.y), float(b.y), float(radius)};
    light.parameters[2] = {float(r.z), float(u.z), float(b.z), float(high)};
    // Patterns on the ground repeat every 1024 m, which keeps them exact in floats.
    auto wrap           = [](double v) { return float(v - 1024 * std::floor(v / 1024)); };
    light.parameters[3] = {wrap(p.x), wrap(p.y), wrap(p.z),
                           float(std::remainder(water_seconds, 64.))};
    light.parameters[4] = {float(p.x), float(p.y), float(p.z), origin ? 1.f : 0.f};

    if (clouds) {
        // Split the seed into small offsets to keep the shader's noise coordinates precise.
        const auto seed     = impl_->surface.planet().settings.seed;
        const auto bits     = std::uint32_t(seed ^ (seed >> 32)) * 2654435761u;
        light.parameters[5] = {float(bits & 1023), float((bits >> 10) & 1023), float(bits >> 20),
                               1.f};
        // About 32 m/s at the equator. Keep time in double until the angles wrap.
        const double phase  = std::remainder(cloud_seconds * 32. / radius, 2 * std::numbers::pi);
        light.parameters[6] = {float(phase), float(.035 * std::sin(11 * phase)),
                               float(.012 * std::sin(23 * phase)), 0};
    }

    const auto screen  = impl_->app.stats();
    const float aspect = float(std::max(1u, screen.width)) / std::max(1u, screen.height);
    const Frustum frustum(view_projection(frame.camera.position, frame.camera.yaw,
                                          frame.camera.pitch, aspect, frame.camera.nearest,
                                          frame.camera.farthest));
    const double far = impl_->builder.range(p);
    std::vector<Draw> woods;
    for (const auto& [key, shown] : impl_->shown) {
        // Skip what lies beyond the horizon. Tiles are under 1.3 radii wide, halved each level.
        const bool trees    = key.first == GroundPatch::forest;
        const double size   = trees                         ? shown.tree_bound
                              : key.first > Tile::max_level ? 1e9
                                                            : 5 * radius / (1 << key.first);
        const auto distance = length(shown.anchor - p);
        // Keep nearby offscreen casters in the light's view.
        const bool caster = trees && light.shadows && distance < size + 210.;
        if (trees && !caster && !frustum.intersects(basis.to_view(shown.anchor), shown.tree_bound))
            continue;
        if (distance > far + size) continue;
        Draw draw{shown.mesh, {impl_->app.white_texture()}, {}};
        draw.material.effect       = EffectId{impl_->sky.slot + 1};
        draw.material.parameters.x = trees ? 1.f : 0.f;
        // The procedural shader computes colors per pixel. Supply representative
        // diffuse albedos for secondary rays and never shade from climate data.
        draw.ray_face_normal = !trees;
        if (origin) draw.material.tint = trees ? Vec3{.07f, .16f, .05f} : Vec3{.16f, .17f, .08f};
        draw.cast_shadows = caster;
        draw.object_id    = shown.object;
        basis.put(draw, shown.anchor, {});
        (trees ? woods : frame.draws).push_back(draw);
    }
    // Front-to-back submission lets nearby leaves hide more distant branches.
    std::sort(woods.begin(), woods.end(),
              [eye = frame.camera.position](const Draw& a, const Draw& b) {
                  const auto da = a.position + eye * -1.f, db = b.position + eye * -1.f;
                  return dot(da, da) < dot(db, db);
              });
    frame.draws.insert(frame.draws.end(), woods.begin(), woods.end());
    for (const auto& [i, loaded] : impl_->roofs) {
        const auto& rock    = impl_->surface.roofs()[i];
        const auto distance = length(rock.origin - p);
        if (distance > 2000 + cave_reach || distance > far + cave_reach) continue;
        Draw draw{loaded.mesh, {impl_->app.white_texture()}, {}};
        draw.material.effect       = EffectId{impl_->sky.slot + 1};
        draw.material.parameters.x = 2;
        if (origin) draw.material.tint = {.24f, .21f, .18f};
        draw.cast_shadows = light.shadows && distance < 210 + cave_reach;
        draw.object_id    = loaded.object;
        basis.put(draw, rock.origin, {});
        frame.draws.push_back(draw);
    }
    if (impl_->cube != Mesh{})
        for (auto id : impl_->surface.nearby(p, 2000).blocks) {
            const auto& b         = impl_->surface.blocks()[id];
            const double distance = length(b.center - p);
            if (distance > far + b.bound || distance > 2000 + b.bound) continue;
            const bool caster = light.shadows && distance < 210 + b.bound;
            if (!caster && !frustum.intersects(basis.to_view(b.center), b.bound)) continue;
            Draw draw{impl_->cube, {impl_->app.white_texture()}, {}};
            draw.object_id       = impl_->blockIds[id];
            draw.scale           = b.size;
            draw.material.tint   = b.tint;
            draw.material.effect = EffectId{};
            draw.cast_shadows    = caster;
            basis.put(draw, b.center, b.rotation);
            frame.draws.push_back(draw);
        }
    return frame;
}
}  // namespace engine::planet
