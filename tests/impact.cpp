#include <algorithm>
#include <cmath>
#include <iostream>

#include "impact/world.h"

#define CHECK(...)                                                             \
    do {                                                                       \
        if (!(__VA_ARGS__)) {                                                  \
            std::cerr << "impact line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                          \
        }                                                                      \
    } while (false)

int main() {
    using namespace impact;
    PublishedSnapshot retained;
    {
        World world;
        retained = world.snapshot();
        CHECK(world.tick() == 0 && retained == world.snapshot());
        CHECK(retained->objects.size() == 80);
        const auto& shot = retained->objects.back();
        CHECK(shot.piece.kind == Kind::projectile && shot.pose.position.z == -7);
        CHECK(std::get<engine::physics::Sphere>(shot.piece.shape).radius == .73f);
        for (int i = 0; i < 43; ++i)
            world.step();
        const auto frame = world.snapshot();
        CHECK(frame == world.snapshot() && frame != retained && frame->tick == 43);
        CHECK(frame->objects.size() == retained->objects.size());
        CHECK(frame->objects.back().pose.position.z > shot.pose.position.z + 3);
        CHECK(std::ranges::any_of(frame->objects, [](const auto& obj) {
            return obj.piece.kind == Kind::masonry && std::abs(obj.pose.position.z) > .1f;
        }));
        CHECK(frame->objects.front().pose.position.y == -.25f);
        world.restart();
        const auto restarted = world.snapshot();
        CHECK(restarted != retained && restarted->tick == 0 && frame->tick == 43);
        CHECK(restarted->objects.back().pose.position.z == -7);
    }
    CHECK(retained->objects.back().pose.position.z == -7 && retained->tick == 0);
}
