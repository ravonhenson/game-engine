#include "tools.h"

#include <array>
#include <iostream>

#include "island/storage.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)
int main() {
    using namespace engine;
    Engine app;
    CHECK(app.open(1100, 680, "World tools test"));
    Overlay overlay(app);
    island::World w;
    island::Tools tools(w);
    const Camera camera{{0, 25, 25}, 0, -.75f};
    const DebugView view{camera, {1100, 680}};
    Input input;
    auto frame = [&](ImVec2 p, bool down) {
        input.begin_frame();
        input.pointer({p.x, p.y, 1100, 680, true});
        input.set(MouseButton::Left, down);
        overlay.begin(input, 1.f / 60);
        tools.update(view, input, 1.f / 60, island::SaveStatus::clean);
        overlay.end();
        return app.render(camera, {});
    };
    for (int i = 0; i < 3; ++i)
        CHECK(frame({520, 310}, false));
    const auto pos    = w.center(w.sites()[0]);
    const auto marker = view.project(pos + Vec3{0, .35f, 0});
    CHECK(marker);
    const auto ray = view.direction(*view.project(pos));
    const auto hit = w.terrain().intersect(camera.position, ray);
    CHECK(hit && std::abs(hit->x - pos.x) < .001f && std::abs(hit->z - pos.z) < .001f);
    const auto prior_revision = w.revision();
    const auto before         = w.sites();
    CHECK(frame(*marker, true));
    CHECK(frame(*marker, false));
    CHECK(w.sites() == before);
    const auto x = *view.project(pos + Vec3{3, .35f, 0});
    CHECK(frame(x, true));
    CHECK(frame({x.x + 30, x.y + 10}, true));
    CHECK(frame({x.x + 30, x.y + 10}, false));
    CHECK(w.sites()[0].x != before[0].x && w.sites()[0].z == before[0].z &&
          w.sites()[1] == before[1]);
    CHECK(w.revision() > prior_revision);
    const auto moved            = w.sites();
    const auto settings         = w.terrain().settings();
    const auto terrain_revision = w.terrain_revision();
    // Exercise a real ImGui terrain slider. Its drag must never move a site.
    CHECK(frame({182, 110}, true));
    CHECK(frame({225, 110}, true));
    CHECK(frame({225, 110}, false));
    CHECK(w.terrain_revision() > terrain_revision && w.terrain().settings() != settings &&
          w.sites() == moved);
    auto click = [&](ImVec2 pixel) { return frame(pixel, true) && frame(pixel, false); };
    CHECK(click({158, 315}));  // Raise
    const auto brush = view.project(w.ground(0, 0));
    CHECK(brush && click(*brush));
    CHECK(w.terrain().edits()[engine::terrain::index(48, 48)] > 0);
    CHECK(click({68, 315}));   // Select
    CHECK(click({233, 382}));  // Place stone
    CHECK(click(*view.project(w.ground(-2, 6))));
    CHECK(w.sites().size() == moved.size() + 1 && w.sites().back().kind == island::Kind::stone);
    constexpr auto file = "tools-gesture-test.world";
    CHECK(island::save(w, file));
    island::World reopened;
    CHECK(island::load(reopened, file));
    CHECK(w.terrain().edits() == reopened.terrain().edits() && w.sites() == reopened.sites() &&
          w.terrain().settings() == reopened.terrain().settings());
    std::filesystem::remove(file);
    Mesh generated;
    const std::array<SurfaceVertex, 3> vertices{
        {{{0, 0, 0}, {0, 1, 0}}, {{0, 0, 1}, {0, 1, 0}}, {{1, 0, 0}, {0, 1, 0}}}};
    const std::array<uint32_t, 3> indices{0, 1, 2}, bad{0, 1, 3};
    CHECK(app.set_mesh(generated, vertices, indices));
    const auto original = generated;
    const auto count    = app.stats().assets.meshes;
    CHECK(!app.set_mesh(generated, vertices, bad));
    CHECK(app.set_mesh(generated, vertices, indices));
    CHECK(generated == original && app.stats().assets.meshes == count);
    auto from_file = app.load_mesh(ASSET_DIR "block.gltf");
    CHECK(from_file.id && !app.set_mesh(from_file, vertices, indices));
    CHECK(app.release_assets() && !app.set_mesh(generated, vertices, indices));
}
