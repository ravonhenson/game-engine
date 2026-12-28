#include "picking.h"

#include <cmath>
#include <iostream>

using namespace engine;
using namespace engine::project;

int main() try {
    editor::Picking picking(ASSET_DIR);
    Scene scene;
    const auto ring                     = scene.add("Ring").id;
    const auto box                      = scene.add("Behind").id;
    const auto pivot                    = scene.add("Pivot").id;
    auto& mesh                          = scene.find(ring)->components["Mesh"];
    mesh                                = MeshRenderer{};
    auto& model                         = std::any_cast<MeshRenderer&>(mesh);
    model.model                         = Asset{"orbit.gltf"};
    scene.find(box)->components["Mesh"] = MeshRenderer{};
    scene.find(box)->pose().position.z  = -2;
    scene.find(box)->pose().scale       = {3, 3, .2f};
    scene.find(ring)->parent            = pivot;
    scene.find(box)->parent             = pivot;
    scene.find(pivot)->pose()           = {{8, 1, -3}, {20, 40, 10}, {2, .6f, 3}};
    scene.find(ring)->pose().rotation.z = 45;
    const Hierarchy tree(scene);
    const auto& world = tree.at(ring).world;
    auto pick         = [&](float x, float y, Id expected, const char* message) {
        auto hit = picking.pick(scene, tree, affine::point(world, {x, y, 2}),
                                affine::vector(world, {0, 0, -1}));
        if (hit != expected) throw std::runtime_error(message);
    };
    pick(0, 0, box, "picked through hole incorrectly");
    pick(1, 0, ring, "missed ring outside unit cube");
    pick(.98f, .8f, box, "picked empty corner of bounds");
    const auto bounds = picking.bounds(*scene.find(ring), tree);
    const auto local  = affine::compose(tree.at(ring).inverse, bounds);
    if (std::abs(local[0] - 2.044f) > .001f || std::abs(local[10] - .044f) > .001f)
        throw std::runtime_error("selection bounds did not use mesh extents");
    model.visible = false;
    pick(1, 0, box, "picked invisible model");
    model.visible = true;
    model.model   = Asset{"missing.gltf"};
    model.shape   = 1;
    pick(0, 0, ring, "missing asset fallback");
    pick(.4f, .4f, box, "sphere corner");
    model.shape = 2;
    pick(.4f, .4f, ring, "cylinder wall");
    if (picking.pick(scene, tree, affine::point(world, {.45f, 2, .45f}),
                     affine::vector(world, {0, -1, 0})))
        throw std::runtime_error("cylinder cap corner");
    picking.clear();
    model.model = Asset{"orbit.gltf"};
    pick(1, 0, ring, "mesh cache reload");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
