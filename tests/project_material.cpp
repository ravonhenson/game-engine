#include <algorithm>
#include <iostream>

#include "embedded_fixture.h"
#include "platform/platform.h"
#include "scene_view.h"

#define CHECK(...)                                                                    \
    do {                                                                              \
        if (!(__VA_ARGS__)) {                                                         \
            std::cerr << "material test line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                 \
        }                                                                             \
    } while (false)

int main() {
    using namespace engine;
    using namespace engine::project;
    fixture::write(FIXTURE_DIR);
    const Schema schema;
    Scene scene;
    scene.add("Camera").components["Camera"] = CameraSettings{};
    scene.add("Parent").pose()               = {{.25f, .3f, 0}, {0, 0, 14}, {.8f, 1, 1}};
    auto& item                               = scene.add("Model");
    item.parent                              = 2;
    item.pose().position                     = {-.2f, 0, 0};
    item.components["Mesh"] = MeshRenderer{.model = {"assembly.gltf"}, .materials = 1};
    scene                   = decode(encode(scene, schema), schema);
    auto* mesh              = scene.find(3)->get<MeshRenderer>("Mesh");
    CHECK(mesh && mesh->materials == 1);
    Engine app;
    CHECK(app.open(480, 320, "Project materials", {}, FIXTURE_DIR));
    Input input;
    CHECK(app.poll(input));
    project_view::View view(app);
    platform::Pixels imported, direct, overridden;
    constexpr auto file = FIXTURE_DIR "/scene.png";
    CHECK(view.play(scene, file) && view.warning().empty());
    CHECK(platform::load_image(file, imported));

    // The editor and player must compose their own entity hierarchy with glTF's.
    auto reference = app.load_model(mesh->model.path);
    CHECK(reference.size() == 3);
    const auto parent = Hierarchy(scene).at(3).world;
    for (auto& d : reference)
        d.world_matrix = affine::compose(parent, d.matrix());
    CHECK(app.render({}, reference, {}, {.sun_radiance = {}, .shadows = false}, file));
    CHECK(platform::load_image(file, direct) && direct.rgba == imported.rgba);
    mesh->materials = 0;
    mesh->color     = {.05f, .12f, .85f};
    CHECK(view.play(scene, file) && view.warning().empty());
    CHECK(platform::load_image(file, overridden));
    int changed = 0;
    for (size_t i = 0; i < imported.rgba.size(); i += 4)
        changed += std::abs(int(imported.rgba[i + 2]) - int(overridden.rgba[i + 2])) > 10;
    CHECK(changed > 500);
    mesh->materials = 1;
    mesh->model     = Asset{"broken-map.gltf"};
    CHECK(view.play(scene) && view.warning().find("lost.png") != std::string::npos);
    CHECK(view.play(scene) && view.warning().find("lost.png") != std::string::npos);
    mesh->model = Asset{"assembly.gltf"};
    CHECK(view.play(scene) && view.warning().empty());

    Scene rig;
    rig.add("Camera").components["Camera"] = CameraSettings{};
    rig.add("Dark").components["Sun"]      = Sun{.intensity = 0, .ambient = 0, .shadows = false};
    auto& target                           = rig.add("Receiver");
    target.pose().position.z               = -4;
    target.components["Mesh"]              = MeshRenderer{.color = {1, 1, 1}};
    auto& group                            = rig.add("Parent");
    group.pose().position.z                = -2;
    const auto parentId                    = group.id;
    for (int i = 0; i < 40; ++i) {
        auto& point  = rig.add("Bulb");
        point.parent = parentId;
        point.components["PointLight"] =
            Point{i == 0 ? Vec3{1, 0, 0} : Vec3{0, 1, 0}, (i == 0 || i == 39) ? 4.f : 0.f, 3.f};
    }
    auto& lamp                   = rig.add("Spot");
    lamp.parent                  = parentId;
    lamp.components["SpotLight"] = Spot{{0, 0, 1}, 4, 3};
    auto center                  = [&] {
        platform::Pixels image;
        if (!view.play(rig, file) || !platform::load_image(file, image))
            return std::array<uint8_t, 3>{};
        const auto i = (image.width * (image.height / 2) + image.width / 2) * 4;
        return std::array{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    const auto rgb = center();
    CHECK(std::ranges::any_of(app.inspect_graph().plan.steps,
                              [](const auto& step) { return step.name == "Light assignment"; }));
    CHECK(rgb[0] > 80 && rgb[1] > 80 && rgb[2] > 80);
    lamp.pose().rotation.y = 180;
    const auto rg          = center();
    CHECK(rg[0] == rgb[0] && rg[1] == rgb[1] && rg[2] < 3);
}
