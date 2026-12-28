#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

#include "assets/animation.h"

#define CHECK(...)                                                          \
    do {                                                                    \
        if (!(__VA_ARGS__)) {                                               \
            std::cerr << "rig line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                       \
        }                                                                   \
    } while (false)

using namespace engine;
namespace {
bool close(float a, float b) {
    return std::abs(a - b) < .002f;
}
bool invalid(auto test) {
    try {
        test();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}
void variant(std::string from, std::string to) {
    std::ifstream in(FIXTURE_DIR "skinning.gltf");
    std::string source(std::istreambuf_iterator<char>{in}, {});
    source.replace(source.find(from), from.size(), to);
    std::ofstream("rig-variant.gltf") << source;
}
}  // namespace

int main() {
    const assets::Catalog catalog(FIXTURE_DIR);
    auto rig = assets::load_rig(catalog, "skinning.gltf");
    CHECK(rig.skeleton.joint_count() == 5 && rig.skeleton.palette_size() == 4);
    CHECK(rig.joint_names == std::vector<std::string>{"first", "root", "third", "last"});
    CHECK(rig.clips.size() == 2 && rig.clip("pivot").duration() == 2.f);
    CHECK(invalid([&] { (void)rig.clip("missing"); }));
    auto mesh = assets::Library(FIXTURE_DIR).mesh("skinning.gltf");
    CHECK(mesh && mesh->vertices.size() == 3);
    const auto& v = mesh->vertices.front();
    CHECK(v.joints[3] == 3 && close(v.weights[0], .2f) && close(v.weights[3], .4f));
    animation::Sampler sampler(rig.clip("move"));
    std::array<Mat4, 4> palette;
    sampler.sample(0, palette);
    const auto identity = model_matrix(Transform{});
    for (const auto& m : palette)
        for (unsigned i = 0; i < 16; ++i)
            CHECK(close(m[i], identity[i]));
    sampler.sample(1, palette);
    CHECK(close(palette[3][12], 1.25f) && close(palette[0][12], 0));
    float offset = 0;
    for (unsigned i = 0; i < 4; ++i)
        offset += v.weights[i] * palette[v.joints[i]][12];
    CHECK(close(offset, .5f));
    sampler.sample(.5f, palette);
    CHECK(close(palette[3][12], .625f));
    animation::Sampler pivot(rig.clip("pivot"));
    pivot.sample(1, palette);
    const auto& m = palette[3];
    // At the translation endpoint, rotation and scale are only halfway through.
    CHECK(close(m[0], 1.5f * std::sqrt(.5f)) && close(m[1], m[0]));
    CHECK(close(m[12] + m[0] * .25f + m[4], 1.5f) && close(m[13] + m[1] * .25f + m[5], 1));
    pivot.sample(2, palette);
    CHECK(close(m[1], 2) && close(m[0], 0));
    CHECK(invalid([&] { pivot.sample(0, std::span(palette).first(3)); }));

    // With no inverse bind accessor glTF supplies identity, even for a non-identity rest pose.
    const assets::Catalog local(".");
    variant("inverseBindMatrices", "unused");
    animation::Sampler unbound(assets::load_rig(local, "rig-variant.gltf").clip("move"));
    unbound.sample(0, palette);
    CHECK(close(palette[0][12], 1) && close(palette[0][13], .5f));
    variant("inverseBindMatrices\": 5", "inverseBindMatrices\": 1");
    CHECK(invalid([&] { (void)assets::load_rig(local, "rig-variant.gltf"); }));
    variant("WEIGHTS_0", "WEIGHTS_1");
    CHECK(!assets::Library(".").mesh("rig-variant.gltf"));
    variant("LINEAR", "STEP");
    CHECK(invalid([&] { (void)assets::load_rig(local, "rig-variant.gltf"); }));
    std::filesystem::remove("rig-variant.gltf");

    const assets::Catalog infantry(ASSET_DIR);
    auto primary = assets::load_rig(infantry, "battlefield/footman.gltf");
    CHECK(primary.joint_names.size() == 10 && primary.clips.size() == 2);
    const auto& idle = primary.clip("idle");
    const auto& walk = primary.clip("walk");
    animation::LocomotionSampler motion(idle, walk, 1.5f);
    std::vector<Mat4> pose(primary.skeleton.palette_size()), reference(pose.size());
    animation::Sampler(walk).sample(.25f, reference);
    motion.sample(3, 1.25, pose);
    CHECK(pose == reference);  // Without a run clip, hold full walk above walking speed.
    motion.sample(.75f, 1.25, pose);
    // At peak stride the left thigh rotates halfway from 0 to .43 radians about its hip.
    CHECK(primary.joint_names[6] == "left thigh");
    CHECK(close(pose[6][5], std::cos(.215f)) && close(pose[6][6], std::sin(.215f)));
    CHECK(close(pose[6][14], -.68f * std::sin(.215f)));
    animation::Sampler(idle).sample(.25f, reference);
    motion.sample(0, 1.25, pose);
    CHECK(pose == reference);
    for (auto name : {"footman_far", "guard", "guard_far", "bearer", "bearer_far"}) {
        auto other = assets::load_rig(infantry, std::string("battlefield/") + name + ".gltf");
        CHECK(other.joint_names == primary.joint_names && other.clips.empty());
    }
    CHECK(invalid([&] { (void)assets::load_rig(infantry, "block.gltf"); }));
}
