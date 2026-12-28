#include "engine/hierarchy.h"

#include <algorithm>
#include <cmath>
#include <iostream>

using namespace engine;
using namespace engine::project;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void reject(auto f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid hierarchy accepted");
}
bool near(const Mat4& a, const Mat4& b) {
    for (unsigned i = 0; i < 16; ++i)
        if (std::abs(a[i] - b[i]) > 2e-4f) return false;
    return true;
}
}  // namespace

int main() try {
    Schema schema;
    Scene scene;
    const auto child                        = scene.add("Child").id;
    const auto parent                       = scene.add("Parent").id;
    const auto grandchild                   = scene.add("Leaf").id;
    scene.find(parent)->pose()              = {{4, 2, 3}, {0, 90, 0}, {2, 2, 2}};
    scene.find(child)->pose()               = {{1, 2, 3}, {10, 20, 30}, {1, 2, 3}};
    scene.find(grandchild)->pose().position = {1, 1, 0};
    const auto original                     = encode(scene, schema);
    require(original.starts_with("scene 1\n"), "flat scene migration");
    const auto before = Hierarchy(scene).at(child).world;
    scene.reparent(grandchild, child, false);
    scene.reparent(child, parent);
    const Hierarchy tree(scene);
    require(near(before, tree.at(child).world), "world pose changed on reparent");
    require(near(affine::compose(tree.at(grandchild).inverse, tree.at(grandchild).world),
                 affine::identity),
            "nested inverse");
    require(tree.subtree(parent) == std::vector<Id>{parent, child, grandchild}, "ancestry");
    const auto saved = encode(scene, schema);
    require(saved.starts_with("scene 2\n") && encode(decode(saved, schema), schema) == saved,
            "child before parent failed to round trip");
    reject([&] { scene.reparent(parent, grandchild); });
    reject([&] { scene.reparent(parent, parent); });
    reject([&] { scene.reparent(child, 900); });
    require(encode(scene, schema) == saved, "failed reparent modified scene");
    reject([&] { decode("scene 2\nentity 1 \"X\" parent 2\n[Transform]\nend\n", schema); });
    reject([&] {
        decode(
            "scene 2\nentity 1 \"X\" parent 2\n[Transform]\nentity 2 \"Y\" parent "
            "1\n[Transform]\nend\n",
            schema);
    });
    const Id copy     = scene.duplicate(parent).id;
    const auto branch = Hierarchy(scene).subtree(copy);
    require(branch.size() == 3 && branch[1] != child && branch[2] != grandchild &&
                scene.find(branch[2])->parent == branch[1],
            "duplicate did not remap the branch");
    scene.remove(copy);
    require(encode(scene, schema) == saved, "delete branch");
    scene.reparent(child, 0);
    require(near(before, local_matrix(scene.find(child)->pose())), "unparent");
    scene.find(parent)->pose().scale = {2, 3, 4};
    reject([&] { scene.reparent(child, parent); });
    require(scene.find(child)->parent == 0, "shear failure modified scene");
    scene.reparent(child, parent, false);
    const auto world = Hierarchy(scene).at(child).world;
    const auto pos   = affine::origin(world);
    require(
        std::abs(pos.x - 16) < 1e-4f && std::abs(pos.y - 8) < 1e-4f && std::abs(pos.z - 1) < 1e-4f,
        "inherit translation, rotation and scale");
    require(near(world, affine::compose(local_matrix(scene.find(parent)->pose()), before)),
            "lost shear in child transform");
    auto external = scene;
    external.reparent(child, 0, false);
    PlaySession play(schema, scene);
    require(!play.patch(scene, external), "live reparent should wait for Stop");
    Entity owner{};
    play.world().each<const Identity, Pose>([&](Entity e, const Identity& identity, Pose& pose) {
        if (identity.id == parent) {
            owner = e;
            pose.position.y += 1;
        }
        if (identity.id == child) require(identity.parent == parent, "ECS parent missing");
    });
    play.step();
    require(std::abs(affine::origin(Hierarchy(play.scene()).at(child).world).y - 9) < .0001f,
            "child didn't follow live parent");
    play.world().destroy(owner);
    const auto spawned = play.world().create(Pose{{3, 4, 5}}, MeshRenderer{});
    play.step();
    const auto* identity = play.world().get<Identity>(spawned);
    require(play.world().size() == 1 && play.scene().objects.size() == 1 && identity &&
                play.scene().objects.front().id == identity->id && !identity->parent &&
                play.scene().objects.front().pose().position == Vec3{3, 4, 5},
            "removing a branch and spawning an independent object in the same tick");
    play.world().destroy(spawned);
    play.step();
    require(play.world().size() == 0 && play.scene().objects.empty(), "runtime orphan");
    for (float yaw : {-90.f, 90.f}) {
        Scene singular;
        singular.add("Parent").pose().rotation = {13, yaw, 60};
        singular.add("Child").parent           = 1;
        const auto prior                       = Hierarchy(singular).at(2).world;
        singular.reparent(2, 0);
        require(near(prior, local_matrix(singular.find(2)->pose())), "Euler singularity");
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
