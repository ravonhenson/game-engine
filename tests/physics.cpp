#include "engine/physics.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

namespace {
using namespace engine::physics;

template <class Error = std::invalid_argument>
bool throws(auto f) {
    try {
        f();
    } catch (const Error&) {
        return true;
    }
    return false;
}

void ground(World& world) {
    (void)world.create(Box{{20, .5f, 20}}, {.motion = Motion::fixed, .pose = {{0, -.5f, 0}}});
}

CharacterState advance(World& world, Character hero, int ticks) {
    for (int i = 0; i < ticks; ++i)
        world.step();
    return world.character_state(hero).value();
}

int solid_characters() {
    World world({.max_bodies = 3, .solid_characters = true});
    ground(world);
    const auto walker  = world.create_character({.position = {-1, 0, 0}});
    const auto blocker = world.create_character();
    CHECK(throws<std::length_error>([&] { (void)world.create_character(); }));
    CHECK(world.set_desired_velocity(walker, {3, 0, 0}));
    const auto stopped = advance(world, walker, 30);
    CHECK(stopped.grounded && stopped.position.x < -.59f && stopped.position.x > -.65f);
    CHECK(world.remove_character(blocker));
    CHECK(advance(world, walker, 30).position.x > .8f);
    return 0;
}

int character_basics() {
    World world({.tick_rate = 30});
    ground(world);
    CHECK(!world.character_state({}) && !world.set_desired_velocity({}, {}));
    CHECK(throws([&] { (void)world.create_character({.height = 0}); }));
    CHECK(throws([&] { (void)world.create_character({.half_width = -1}); }));
    CHECK(throws([&] { (void)world.create_character({.step_height = -1}); }));
    CHECK(throws([&] { (void)world.create_character({.max_slope_degrees = 90}); }));
    const auto hero = world.create_character({.position = {0, 2, 0}});
    CHECK(throws([&] { world.set_desired_velocity(hero, {0, 1, 0}); }));
    CHECK(throws(
        [&] { world.set_desired_velocity(hero, {std::numeric_limits<float>::infinity(), 0, 0}); }));
    const auto falling = advance(world, hero, 1);
    CHECK(!falling.grounded && std::abs(falling.velocity.y + 9.81f / 30) < .001f);
    const auto resting = advance(world, hero, 60);
    CHECK(resting.grounded && std::abs(resting.position.y) < .001f);
    for (int i = 0; i < 120; ++i) {
        const auto state = advance(world, hero, 1);
        CHECK(state.grounded && std::abs(state.position.y - resting.position.y) < .0001f);
        CHECK(engine::dot(state.velocity, state.velocity) < .000001f);
    }
    CHECK(world.set_desired_velocity(hero, {1, 0, -2}));
    const auto walking = advance(world, hero, 30);
    CHECK(walking.grounded && std::abs(walking.position.x - 1) < .001f);
    CHECK(std::abs(walking.position.z + 2) < .001f);
    CHECK(std::abs(walking.velocity.z + 2) < .001f);

    World preview;
    const auto other = preview.create_character();
    CHECK(!preview.character_state(hero) && !world.remove_character(other));
    CHECK(!world.set_desired_velocity(other, {}));
    CHECK(world.remove_character(hero));
    const auto replacement = world.create_character();
    CHECK(replacement != hero && !world.character_state(hero));
    CHECK(!world.remove_character(hero) && !world.set_desired_velocity(hero, {}));
    return 0;
}

int character_obstacles() {
    for (float rise : {.25f, .35f, .36f, .6f}) {
        World world;
        ground(world);
        (void)world.create(Box{{3, rise / 2, 5}},
                           {.motion = Motion::fixed, .pose = {{4, rise / 2, 0}}});
        const auto hero = world.create_character({.step_height = .35f});
        CHECK(world.set_desired_velocity(hero, {2, 0, 0}));
        const auto state = advance(world, hero, 90);
        CHECK(state.grounded);
        if (rise <= .35f) {
            CHECK(state.position.x > 2.9f && std::abs(state.position.y - rise) < .002f);
            CHECK(std::abs(state.velocity.x - 2) < .001f);
        } else {
            CHECK(state.position.x > .65f && state.position.x <= .701f);
            CHECK(std::abs(state.position.y) < .002f && std::abs(state.velocity.x) < .001f);
        }
    }
    for (float degrees : {44.f, 46.f}) {
        World world;
        ground(world);
        // Rotate the ramp around Z and place the low end of its top face at (1, 0, 0).
        const float a = degrees * std::numbers::pi_v<float> / 180;
        const float c = std::cos(a), s = std::sin(a);
        const Pose ramp{{1 + 5 * c + s, 5 * s - c, 0}, {0, 0, std::sin(a / 2), std::cos(a / 2)}};
        (void)world.create(Box{{5, 1, 5}}, {.motion = Motion::fixed, .pose = ramp});
        const auto hero = world.create_character({.max_slope_degrees = 45});
        CHECK(world.set_desired_velocity(hero, {2, 0, 0}));
        const auto state = advance(world, hero, 120);
        CHECK(state.grounded);
        if (degrees < 45) {
            CHECK(state.position.x > 2 && state.position.y > 1.4f);
            CHECK(state.velocity.x > 0 && state.velocity.y > 0);
            CHECK(world.set_desired_velocity(hero, {}));
            const auto stopped = advance(world, hero, 120);
            CHECK(stopped.grounded && std::abs(stopped.position.y - state.position.y) < .001f);
        } else {
            CHECK(state.position.x > .65f && state.position.x < 1);
            CHECK(std::abs(state.position.y) < .002f && std::abs(state.velocity.x) < .001f);
        }
    }
    return 0;
}

std::vector<CharacterState> wall_run() {
    World world;
    ground(world);
    (void)world.create(Box{{.5f, 2, 5}}, {.motion = Motion::fixed, .pose = {{2.5f, 1, 0}}});
    const auto hero = world.create_character({.position = {0, .5f, 0}});
    std::vector<CharacterState> path;
    for (int tick = 0; tick < 180; ++tick) {
        world.set_desired_velocity(hero, {2, 0, tick < 120 ? 0.f : -1.f});
        path.push_back(advance(world, hero, 1));
    }
    return path;
}

int character_replay() {
    const auto path   = wall_run();
    const auto replay = wall_run();
    for (std::size_t i = 0; i < path.size(); ++i) {
        CHECK(path[i].position == replay[i].position);
        CHECK(path[i].velocity == replay[i].velocity);
        CHECK(path[i].grounded == replay[i].grounded);
        if (i > 0) {
            const auto dx = path[i].position.x - path[i - 1].position.x;
            CHECK(std::abs(path[i].velocity.x - 60 * dx) < .0001f);
        }
    }
    CHECK(path[30].grounded && std::abs(path[30].velocity.x - 2) < .001f);
    for (int i = 60; i < 120; ++i) {
        CHECK(path[i].grounded && path[i].position.x > 1.65f && path[i].position.x <= 1.701f);
        CHECK(std::hypot(path[i].velocity.x, path[i].velocity.z) < .001f);
    }
    CHECK(std::abs(path.back().position.z + 1) < .001f);
    CHECK(std::abs(path.back().velocity.x) < .001f && std::abs(path.back().velocity.z + 1) < .001f);
    return 0;
}
}  // namespace

int main() {
    using namespace engine::physics;
    CHECK(solid_characters() == 0);
    CHECK(character_basics() == 0);
    CHECK(character_obstacles() == 0);
    CHECK(character_replay() == 0);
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
