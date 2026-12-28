#include "impact/world.h"

#include <algorithm>
#include <utility>

#include "engine/world.h"

namespace impact {
using namespace engine::physics;
using engine::Vec3;

struct World::Impl {
    engine::physics::World simulation{{.max_bodies = 128, .tick_rate = tick_rate}};
    engine::World entities;
    std::uint64_t tick{};
    PublishedSnapshot published;

    Impl() {
        auto block = [&](Kind kind, Vec3 position, Vec3 size, int row = 0, int column = 0) {
            const auto motion = kind == Kind::masonry ? Motion::dynamic : Motion::fixed;
            const Box box{size * .5f};
            auto body = simulation.create(box, {.motion = motion, .pose = {position}});
            (void)entities.create(body, Piece{kind, box, row, column});
        };
        block(Kind::floor, {0, -.25f, 0}, {20, .5f, 20});
        for (float x : {-5.5f, 5.5f}) {
            block(Kind::pier, {x, 2, 0}, {1.96f, 4, 2});
            block(Kind::footing, {x, .29f, 0}, {1.96f, .58f, 2.3f});
            block(Kind::inset, {x, 2.51f, 1.04f}, {.84f, 2.1f, .08f});
            block(Kind::trim, {x, 2.67f, 1.11f}, {.12f, 1.78f, .06f});
            block(Kind::trim, {x, 3.64f, 0}, {2.f, .18f, 2.25f});
            block(Kind::coping, {x, 4.05f, 0}, {2, .43f, 2.3f});
            for (float side : {-1.f, 1.f})
                block(Kind::pier, {x + .62f * side, 4.55f, 0}, {.65f, .57f, 2.25f});
        }
        // Seven staggered courses, with gaps in the battlements.
        for (int row = 0; row < 7; ++row) {
            const bool offset = row % 2;
            for (int i = 0; i < 9 + offset; ++i) {
                if (row == 6 && i % 2) continue;
                const bool half = offset && (i == 0 || i == 9);
                const float x   = std::clamp(i - (offset ? 4.5f : 4.f), -4.25f, 4.25f);
                block(Kind::masonry, {x, .25f + row * .501f, 0}, {half ? .495f : .995f, .5f, .76f},
                      row, i);
            }
        }
        constexpr Sphere sphere{.73f};
        const auto shot = simulation.create(
            sphere, {.pose = {{-.5f, 2.45f, -7}}, .linear_velocity = {1.5f, 0, 19}});
        (void)entities.create(shot, Piece{Kind::projectile, sphere});
    }
};

World::World() : impl_(std::make_unique<Impl>()) {}
World::~World() = default;
void World::restart() {
    impl_ = std::make_unique<Impl>();
}
std::uint64_t World::tick() const {
    return impl_->tick;
}

void World::step() {
    auto& state = *impl_;
    state.simulation.step();
    ++state.tick;
    state.published.reset();
}

PublishedSnapshot World::snapshot() const {
    auto& state = *impl_;
    if (!state.published) {
        std::vector<Object> objects;
        objects.reserve(state.entities.size());
        state.entities.each<const Body, const Piece>(
            [&](engine::Entity, const Body& body, const Piece& piece) {
                objects.push_back({piece, state.simulation.pose(body).value()});
            });
        state.published = std::make_shared<const Snapshot>(state.tick, std::move(objects));
    }
    return state.published;
}
}  // namespace impact
