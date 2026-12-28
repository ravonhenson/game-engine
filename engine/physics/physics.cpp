#include "engine/physics.h"

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <vector>

// Jolt's configuration header must precede the other Jolt headers.
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

namespace engine::physics {
namespace {
// Registration is process-wide. All worlds, including editor previews, share it.
struct Runtime {
    Runtime() {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory;
        JPH::RegisterTypes();
    }
    ~Runtime() {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
};
constexpr JPH::ObjectLayer fixed_layer = 0, moving_layer = 1;
JPH::Vec3 vector(Vec3 v) {
    return {v.x, v.y, v.z};
}
}  // namespace

struct World::Impl {
    struct Slot {
        JPH::BodyID id;
        std::uint64_t ticket{};
    };
    std::vector<Slot> slots;
    float dt;
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback scratch{4u << 20};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;

    explicit Impl(Settings config) : slots(config.max_bodies), dt(1.f / config.tick_rate) {
        layers.MapObjectToBroadPhaseLayer(fixed_layer, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(moving_layer, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(fixed_layer, moving_layer);
        pairs.EnableCollision(moving_layer, moving_layer);
        filter.emplace(layers, 2, pairs, 2);
        const auto capacity = config.max_bodies;
        system.Init(capacity, 0, std::max(1024u, capacity * 4), std::max(1024u, capacity * 2),
                    layers, *filter, pairs);
        system.SetGravity(vector(config.gravity));
    }

    ~Impl() {
        for (auto& slot : slots)
            if (slot.ticket) destroy(slot);
    }

    Body create(JPH::RefConst<JPH::Shape> shape, const BodySettings& settings) {
        const auto [p, q] = settings.pose;
        const auto v      = settings.linear_velocity;
        const bool moving = settings.motion == Motion::dynamic;
        if (!is_finite(p) || !is_unit(q) || !is_finite(v) ||
            (!moving && (settings.motion != Motion::fixed || dot(v, v) != 0)))
            throw std::invalid_argument("invalid rigid body settings");
        JPH::BodyCreationSettings desc(
            shape.GetPtr(), JPH::RVec3(p.x, p.y, p.z), JPH::Quat(q.x, q.y, q.z, q.w),
            moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
            moving ? moving_layer : fixed_layer);
        desc.mLinearVelocity = vector(v);
        auto id              = system.GetBodyInterface().CreateAndAddBody(
            desc, moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        if (id.IsInvalid()) throw std::length_error("physics world is full");
        // Jolt recycles indices and has short sequence numbers. Keep engine references
        // unique across slot reuse, world deletion and simultaneous preview worlds.
        static std::atomic<std::uint64_t> next{1};
        auto& slot = slots[id.GetIndex()];
        slot       = {id, next.fetch_add(1, std::memory_order_relaxed)};
        return {id.GetIndex(), slot.ticket};
    }

    bool contains(Body body) const {
        return body.ticket_ && body.index_ < slots.size() &&
               slots[body.index_].ticket == body.ticket_;
    }

    void destroy(Slot& slot) {
        auto& bodies = system.GetBodyInterface();
        bodies.RemoveBody(slot.id);
        bodies.DestroyBody(slot.id);
        slot = {};
    }
};

World::World(Settings settings) {
    constexpr auto max_bodies =
        std::min({JPH::PhysicsSystem::cMaxBodiesLimit, JPH::PhysicsSystem::cMaxBodyPairsLimit / 4,
                  JPH::PhysicsSystem::cMaxContactConstraintsLimit / 2});
    if (!settings.tick_rate || !settings.max_bodies || settings.max_bodies > max_bodies ||
        !is_finite(settings.gravity))
        throw std::invalid_argument("invalid physics world settings");
    static Runtime runtime;
    impl_ = std::make_unique<Impl>(settings);
}
World::~World() = default;

Body World::create(Box box, BodySettings settings) {
    const auto h = box.half_extents;
    if (!is_finite(h) || h.x <= 0 || h.y <= 0 || h.z <= 0)
        throw std::invalid_argument("invalid box half extents");
    return impl_->create(new JPH::BoxShape(vector(h), 0.f), settings);
}
Body World::create(Sphere sphere, BodySettings settings) {
    if (!std::isfinite(sphere.radius) || sphere.radius <= 0)
        throw std::invalid_argument("invalid sphere radius");
    return impl_->create(new JPH::SphereShape(sphere.radius), settings);
}
std::optional<Pose> World::pose(Body body) const {
    if (!impl_->contains(body)) return std::nullopt;
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->system.GetBodyInterface().GetPositionAndRotation(impl_->slots[body.index_].id, p, q);
    return Pose{{float(p.GetX()), float(p.GetY()), float(p.GetZ())},
                {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
}
bool World::remove(Body body) {
    if (!impl_->contains(body)) return false;
    impl_->destroy(impl_->slots[body.index_]);
    return true;
}
void World::step() {
    auto& w = *impl_;
    if (w.system.Update(w.dt, 1, &w.scratch, &w.jobs) != JPH::EPhysicsUpdateError::None)
        throw std::runtime_error("physics update exceeded contact capacity");
}
}  // namespace engine::physics
