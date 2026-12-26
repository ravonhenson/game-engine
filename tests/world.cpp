#include "engine/world.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace engine;

struct Position {
    int x, z;
};
struct Velocity {
    int x, z;
};
struct alignas(128) Wide {
    int value;
};

void check(bool result, int line) {
    if (!result) throw std::runtime_error("ECS check failed at line " + std::to_string(line));
}
#define CHECK(test) check((test), __LINE__)

void placement() {
    World world;
    std::vector<Entity> handles;
    for (int i = 0; i < 2051; ++i) {
        const Position p{i, 0};
        const Velocity v{1, 2};
        handles.push_back(i % 2 ? world.create(p, v) : world.create(v, p));
    }
    const auto fixed = world.create(Position{-1, 0});
    const auto empty = world.create();
    CHECK(world.size() == handles.size() + 2);
    std::size_t total = 0, chunks = 0;
    world.each_chunk<Position, const Velocity>([&](std::span<const Entity> owners,
                                                   std::span<Position> pos,
                                                   std::span<const Velocity> vel) {
        CHECK(owners.size() == pos.size() && pos.size() == vel.size());
        ++chunks;
        for (std::size_t i = 0; i < pos.size(); ++i) {
            CHECK(owners[i] == handles[total++]);
            pos[i].z += vel[i].z;
        }
    });
    CHECK(total == handles.size() && chunks == 4);
    CHECK(world.get<Position>(fixed)->z == 0 && !world.get<Position>(empty));
    world.destroy(handles.front());
    CHECK(world.get<Position>(handles.back())->x == 2050);
    const auto recycled = world.create(Position{9, 9});
    CHECK(recycled.index == handles[0].index && !world.alive(handles[0]));
    world.destroy(handles[0]);
    world.set(handles[0], Velocity{});
    CHECK(world.alive(recycled) && !world.get<Velocity>(recycled));

    for (std::size_t i = 1; i < handles.size(); ++i) {
        auto e = handles[i];
        world.set(e, Wide{int(i)});
        world.remove<Velocity>(e);
        world.remove<Velocity>(e);
        CHECK(reinterpret_cast<std::uintptr_t>(world.get<Wide>(e)) % alignof(Wide) == 0);
    }
    total = 0;
    world.each<const Wide, Position>([&](Entity e, const Wide& w, Position& p) {
        CHECK(handles.at(w.value) == e && p.x == w.value && p.z == 2);
        world.remove<Wide>(e);
        world.set(e, Velocity{3, 4});
        ++total;
    });
    CHECK(total == handles.size() - 1);
    for (std::size_t i = 1; i < handles.size(); ++i) {
        auto e = handles[i];
        CHECK(world.get<Position>(e)->x == int(i) && world.get<Velocity>(e)->z == 4);
        CHECK(!world.get<Wide>(e));
    }
    world.each<>([&](Entity e) { world.destroy(e); });
    CHECK(world.size() == 0 && !world.alive(empty));
}

void deferred() {
    World world;
    const auto first  = world.create(Position{1, 2});
    const auto second = world.create(Position{2, 1});
    Entity child{};
    unsigned visits = 0;
    world.each<Position>([&](Entity e, Position& p) {
        ++visits;
        if (e == first) {
            world.destroy(second);
            world.set(second, Wide{});
            child = world.create(Velocity{1, 2}, p, Wide{42});
            world.set(child, Velocity{7, 8});
            world.set(first, Velocity{3, 4});
            world.each<const Position>([&](Entity inner, const Position&) {
                if (inner == first) world.remove<Velocity>(inner);
            });
            CHECK(!world.alive(child) && world.alive(second) && world.size() == 2);
            CHECK(!world.get<Velocity>(e));
            p.x = 99;
        }
    });
    CHECK(visits == 2 && world.size() == 2);
    CHECK(!world.alive(second) && !world.get<Velocity>(first));
    CHECK(world.get<Position>(first)->x == 99 && world.get<Position>(child)->x == 1);
    CHECK(world.get<Velocity>(child)->x == 7 && world.get<Wide>(child)->value == 42);
}

void failures() {
    World world;
    Entity original = world.create(Position{11, 0}), canceled;
    try {
        world.each<Position>([&](Entity e, Position&) {
            world.destroy(e);
            canceled = world.create(Position{42, 0});
            throw std::logic_error("stop iteration");
        });
        CHECK(false);
    } catch (const std::logic_error&) {
    }
    CHECK(world.alive(original) && !world.alive(canceled));
    const auto reused = world.create();
    CHECK(reused.index == canceled.index && reused != canceled);
    try {
        world.each<Position>([&](Entity e, Position&) {
            world.set(e, std::array<std::byte, ChunkLayout::bytes>{});
            canceled = world.create();
        });
        CHECK(false);
    } catch (const std::length_error&) {
    }
    CHECK(world.size() == 2 && world.get<Position>(original)->x == 11 && !world.alive(canceled));
    world.each<Position>([&](Entity e, Position&) { world.destroy(e); });
    CHECK(world.size() == 1 && world.alive(reused));
}
}  // namespace

int main() {
    try {
        placement();
        deferred();
        failures();
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
