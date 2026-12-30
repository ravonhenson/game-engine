#include <chrono>
#include <iostream>

#include "engine/document.h"

namespace fs = std::filesystem;
using namespace engine;
using namespace engine::project;
namespace {
struct Health {
    float current = 25;
    int limit     = 100;
    bool regen    = true;
};
void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
void reject(auto fn) {
    try {
        fn();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Invalid project data accepted");
}
struct Temp {
    fs::path root =
        fs::temp_directory_path() /
        ("editor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { require(fs::create_directory(root), "temp directory"); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}  // namespace

int main() try {
    Temp tmp;
    auto p = create(tmp.root / "My game");
    require(open(p.root / "project.toml").scene == p.scene, "manifest path");
    reject([&] { (void)create(p.root); });
    Schema schema;
    schema.component<Health>("Health")
        .field("Current", &Health::current, 0, 100)
        .field("Limit", &Health::limit, 1, 100)
        .field("Regen", &Health::regen);
    schema.system([](World& world, const Tick&) {
        world.each<Health>([](Entity, Health& h) {
            if (h.regen && h.current < h.limit) ++h.current;
        });
    });
    reject([&] { schema.component<Health>("Other"); });
    reject([&] { schema.component<Health>("Transform"); });
    {
        Scene rig;
        for (int i = 0; i < 20; ++i) {
            auto& lamp                    = rig.add("Lamp");
            lamp.components["PointLight"] = Point{.power = 3, .range = float(i)};
            lamp.components["SpotLight"]  = Spot{.angle = 45};
        }
        const auto roundTrip = decode(encode(rig, schema), schema);
        require(roundTrip.objects.size() == 20 &&
                    roundTrip.objects.back().get<Point>("PointLight")->range == 19 &&
                    roundTrip.objects.front().get<Spot>("SpotLight")->angle == 45,
                "multiple point and spot lights");
        rig.objects.front().get<Spot>("SpotLight")->angle = 91;
        reject([&] { (void)encode(rig, schema); });
    }
    Document doc(schema, p);
    const auto original         = encode(doc.scene(), schema);
    auto& object                = doc.edit().add("Hero \"one\"");
    const auto id               = object.id;
    object.components["Health"] = schema.type("Health").defaults;
    auto& field                 = schema.type("Health").fields.front();
    field.write(object.components.at("Health"), 32.f);
    require(doc.commit() && doc.dirty(), "dirty after add");
    doc.save();
    require(!doc.dirty(), "clean after save");
    const auto saved = read_file(p.scene);
    auto scene       = decode(saved, schema);
    require(encode(scene, schema) == saved, "round trip");
    PlaySession play(schema, scene);
    play.step();
    auto& value = *play.scene().find(id)->get<Health>("Health");
    require(value.current == 33, "game system");
    value.current = 82;
    play.apply(id, "Health");
    play.step();
    require(value.current == 83 && scene.find(id)->get<Health>("Health")->current == 32,
            "play isolation");
    require(std::abs(play.scene().find(4)->pose().rotation.y - 1.5f) < .00001f &&
                scene.find(4)->pose().rotation.y == 0,
            "spin behavior");
    require(play.tick() == 2 && read_file(p.scene) == saved, "play changed source");
    auto external                                   = scene;
    external.find(id)->get<Health>("Health")->regen = false;
    external.find(4)->pose().position.x             = 10;
    require(play.patch(scene, external), "live patch");
    play.step();
    require(value.current == 83 && !value.regen && play.scene().find(4)->pose().position.x == 10 &&
                play.scene().find(4)->pose().rotation.y > 2 && play.tick() == 3,
            "live patch reset runtime state");
    external.remove(4);
    require(!play.patch(scene, external) && play.scene().find(4), "partial structural patch");
    const auto spawned = play.world().create(Pose{}, MeshRenderer{});
    play.step();
    const auto runtime_id = play.world().get<Identity>(spawned)->id;
    require(play.scene().find(runtime_id)->components.contains("Mesh") && !scene.find(runtime_id),
            "spawned geometry missing from play");
    play.world().remove<MeshRenderer>(spawned);
    play.world().set(spawned, Health{});
    play.step();
    require(!play.scene().find(runtime_id)->components.contains("Mesh") &&
                play.scene().find(runtime_id)->get<Health>("Health")->current == 26,
            "runtime component change");
    play.world().destroy(spawned);
    play.step();
    require(!play.scene().find(runtime_id), "destroyed entity visible in play");
    doc.edit().find(id)->pose().position.x = 8;
    doc.edit().find(id)->pose().position.x = 9;
    doc.commit();
    doc.undo();
    require(!doc.dirty() && doc.can_redo(), "undo drag as one change");
    doc.redo();
    require(doc.dirty(), "redo");
    const Id copy = doc.edit().duplicate(id).id;
    doc.commit();
    require(doc.edit().remove(copy), "remove duplicated");
    doc.commit();
    doc.undo();
    require(doc.scene().objects.back().id == copy, "restore duplicate");
    save_file(p.scene, original);
    require(!doc.poll() && !doc.error().empty() && doc.dirty(), "conflict");
    reject([&] { doc.save(); });
    require(read_file(p.scene) == original, "overwrote external changes");
    doc.reload();
    require(!doc.can_undo() && !doc.dirty(), "reload");
    for (std::string invalid :
         {"scene 1\n", "scene 8\nend\n", "scene 1\nentity 1 \"No transform\"\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\nScale = -1 1 1\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\n[Mesh]\nModel = \"../escape.glb\"\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\n[Health]\nCurrent = 999\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\n[Transform]\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\n[Camera]\nentity 2 "
          "\"B\"\n[Transform]\n[Camera]\nend\n",
          "scene 1\nentity 1 \"A\"\n[Transform]\nentity 1 \"B\"\n[Transform]\nend\n",
          "scene 1\nentity 1 \"A\"\n[Unknown]\nend\n"}) {
        save_file(p.scene, invalid);
        require(!doc.poll() && !doc.error().empty() && encode(doc.scene(), schema) == original,
                "bad reload changed scene");
    }
    save_file(p.scene, saved);
    require(
        doc.poll() && doc.error().empty() && !doc.dirty() && encode(doc.scene(), schema) == saved,
        "valid reload after error");
    auto manifest = p.root / "project.toml";
    save_file(tmp.root / "escape.scene", original);
    save_file(manifest, "version = 1\nname = \"Game\"\nstart_scene = \"../escape.scene\"\n");
    reject([&] { (void)open(p.root); });
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
