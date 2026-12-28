#include "engine/physics.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

namespace {
template <class Error = std::invalid_argument>
bool throws(auto f) {
    try {
        f();
    } catch (const Error&) {
        return true;
    }
    return false;
}
}  // namespace

int main() {
    using namespace engine::physics;
    CHECK(throws([] { World({.tick_rate = 0}); }));
    CHECK(throws([] { World({.max_bodies = 0}); }));
    CHECK(throws([] { World({.max_bodies = std::numeric_limits<unsigned>::max()}); }));
    World world({.max_bodies = 2});
    CHECK(!world.pose({}) && !world.remove({}));
    CHECK(throws([&] { (void)world.create(Box{{1, 0, 1}}); }));
    CHECK(throws([&] { (void)world.create(Sphere{std::numeric_limits<float>::quiet_NaN()}); }));
    CHECK(throws([&] { (void)world.create(Sphere{1}, {.pose = {.rotation = {0, 0, 0, 0}}}); }));
    const auto floor =
        world.create(Box{{5, .5f, 5}}, {.motion = Motion::fixed, .pose = {{0, -.5f, 0}}});
    const auto ball = world.create(Sphere{.5f}, {.pose = {{0, 3, 0}}});
    CHECK(throws<std::length_error>([&] { (void)world.create(Sphere{.1f}); }));
    CHECK(world.pose(ball)->position.y == 3);
    world.step();
    CHECK(world.pose(ball)->position.y < 3);
    Body old;
    {
        World preview({.max_bodies = 1, .tick_rate = 30, .gravity = {}});
        const auto q = std::sqrt(.5f);
        old = preview.create(Box{{1, 1, 1}},
                             {.pose = {.rotation = {0, q, 0, q}}, .linear_velocity = {3, 0, 0}});
        CHECK(!preview.pose(floor) && !preview.remove(ball) && !world.pose(old));
        preview.step();
        CHECK(std::abs(preview.pose(old)->position.x - .1f) < .001f);
        CHECK(preview.pose(old)->position.y == 0 &&
              std::abs(preview.pose(old)->rotation.y - q) < .001f);
    }
    for (int i = 1; i < 240; ++i)
        world.step();
    CHECK(world.pose(floor)->position.y == -.5f);
    // Jolt allows 2 cm of penetration at rest, plus floating-point rounding.
    const auto resting = world.pose(ball)->position.y;
    CHECK(resting >= .4799f && resting <= .5001f);
    world.step();
    CHECK(std::abs(world.pose(ball)->position.y - resting) < .0001f);
    CHECK(world.remove(ball));
    CHECK(!world.remove(ball) && !world.pose(ball));
    for (int i = 0; i < 260; ++i) {
        const auto replacement = world.create(Sphere{.5f}, {.pose = {{0, 1, 0}}});
        CHECK(!world.pose(old) && !world.pose(ball) && !world.remove(ball));
        CHECK(world.remove(replacement));
    }
}
