#include "engine/physics.h"

#include <algorithm>
#include <atomic>
#include <map>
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
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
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
// Gravity at any point, either uniform or toward a planet's center.
struct Pull {
    Vec3 uniform;
    std::optional<Vec3> center;
    float strength;

    explicit Pull(const Settings& s)
        : uniform(s.gravity), center(s.center), strength(std::sqrt(dot(s.gravity, s.gravity))) {}
    JPH::Vec3 up(JPH::Vec3 p) const {
        return center ? (p - vector(*center)).NormalizedOr(JPH::Vec3::sAxisY())
                      : JPH::Vec3::sAxisY();
    }
    JPH::Vec3 at(JPH::Vec3 p) const { return center ? up(p) * -strength : vector(uniform); }
};

struct Controller {
    JPH::CharacterVirtual character;
    JPH::CharacterVirtual::ExtendedUpdateSettings movement;
    float step_height;
    Vec3 desired{};
    VerticalMotion pending{};
    CharacterState state;

    Controller(const JPH::CharacterVirtualSettings& desc, CharacterSettings settings,
               const Pull& pull, JPH::PhysicsSystem& system, JPH::TempAllocator& scratch)
        : character(&desc, vector(settings.position), JPH::Quat::sIdentity(), &system),
          step_height(settings.step_height),
          state{settings.position, settings.velocity} {
        stand(pull.up(character.GetPosition()));
        character.SetLinearVelocity(vector(settings.velocity));
        character.RefreshContacts(system.GetDefaultBroadPhaseLayerFilter(moving_layer),
                                  system.GetDefaultLayerFilter(moving_layer), {}, {}, scratch);
        state.grounded = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    }

    void stand(JPH::Vec3 up) {
        character.SetUp(up);
        character.SetRotation(JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), up));
        movement.mWalkStairsStepUp     = up * step_height;
        movement.mStickToFloorStepDown = -movement.mWalkStairsStepUp;
    }

    // The average walkable surface underfoot, ignoring walls and slopes too steep to climb.
    JPH::Vec3 floor(JPH::Vec3 up) const {
        auto sum = JPH::Vec3::sZero();
        for (const auto& contact : character.GetActiveContacts())
            if (contact.mHadCollision && !character.IsSlopeTooSteep(contact.mSurfaceNormal) &&
                contact.mSurfaceNormal.Dot(up) > 0)
                sum += contact.mSurfaceNormal;
        return sum.NormalizedOr(up);
    }

    void step(float dt, const Pull& pull, JPH::PhysicsSystem& system, JPH::TempAllocator& scratch) {
        const auto before  = character.GetPosition();
        const auto gravity = pull.at(before);
        const auto up      = pull.up(before);
        auto wanted        = vector(desired);
        if (pull.center) {
            stand(up);
            const auto level = wanted - up * wanted.Dot(up);
            wanted           = level.NormalizedOr(JPH::Vec3::sZero()) * wanted.Length();
        }
        const auto motion = pending;
        pending           = {};
        const bool detach = motion.delta_speed > 0 || motion.buoyancy >= 1;
        // Follow the ground at full pace. A level push into a slope would turn downhill.
        const auto normal = floor(up);
        if (!detach && state.grounded && !wanted.IsNearZero()) {
            const auto along = wanted - up * (wanted.Dot(normal) / up.Dot(normal));
            // Press into the surface, not down, so contact holds without sliding.
            wanted = along.Normalized() * wanted.Length() - normal * (pull.strength * dt);
        }
        // Integrate falling speed separately from the displacement of a stair climb.
        const auto vertical = up * character.GetLinearVelocity().Dot(up);
        auto base           = state.grounded ? character.GetGroundVelocity() : vertical;
        if (!state.grounded || detach) {
            base += gravity * dt;
            const float speed = base.Dot(up);
            const float next =
                (speed + motion.delta_speed - gravity.Dot(up) * motion.buoyancy * dt) /
                (1.f + motion.drag * dt);
            base += up * (next - speed);
        }
        auto options = movement;
        if (detach) {
            options.mWalkStairsStepUp     = JPH::Vec3::sZero();
            options.mStickToFloorStepDown = JPH::Vec3::sZero();
        }
        character.SetLinearVelocity(wanted + base);
        character.ExtendedUpdate(dt, gravity, options,
                                 system.GetDefaultBroadPhaseLayerFilter(moving_layer),
                                 system.GetDefaultLayerFilter(moving_layer), {}, {}, scratch);
        // ExtendedUpdate only holds the ground while moving level or down. Walking up and
        // over a crest must hold it too.
        if (!detach && state.grounded &&
            character.GetGroundState() == JPH::CharacterBase::EGroundState::InAir)
            character.StickToFloor(movement.mStickToFloorStepDown,
                                   system.GetDefaultBroadPhaseLayerFilter(moving_layer),
                                   system.GetDefaultLayerFilter(moving_layer), {}, {}, scratch);
        // ExtendedUpdate can slide, step or stop while retaining the requested velocity.
        const auto p   = character.GetPosition();
        const auto v   = (p - before) / dt;
        state.position = {p.GetX(), p.GetY(), p.GetZ()};
        state.velocity = {v.GetX(), v.GetY(), v.GetZ()};
        state.grounded = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    }
};
}  // namespace

struct Piece::Data {
    JPH::RefConst<JPH::Shape> shape;
};

struct World::Impl {
    struct Slot {
        JPH::BodyID id;
        std::uint64_t ticket{};
    };
    std::vector<Slot> slots;
    float dt;
    Pull pull;
    bool solid_characters;
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback scratch{4u << 20};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;
    JPH::BodyIDVector awake;
    // Ticket order keeps character updates in creation order across replays.
    std::map<std::uint64_t, Controller> characters;

    explicit Impl(Settings config)
        : slots(config.max_bodies),
          dt(1.f / config.tick_rate),
          pull(config),
          solid_characters(config.solid_characters) {
        layers.MapObjectToBroadPhaseLayer(fixed_layer, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(moving_layer, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(fixed_layer, moving_layer);
        pairs.EnableCollision(moving_layer, moving_layer);
        filter.emplace(layers, 2, pairs, 2);
        const auto capacity = config.max_bodies;
        system.Init(capacity, 0, std::max(1024u, capacity * 4), std::max(1024u, capacity * 2),
                    layers, *filter, pairs);
        system.SetGravity(config.center ? JPH::Vec3::sZero() : vector(config.gravity));
    }

    ~Impl() {
        for (auto& slot : slots)
            if (slot.ticket) destroy(slot);
    }

    Body create(JPH::RefConst<JPH::Shape> shape, const BodySettings& settings) {
        const auto [p, q] = settings.pose;
        const auto v      = settings.linear_velocity;
        const auto spin   = settings.angular_velocity;
        const bool moving = settings.motion == Motion::dynamic;
        if (!is_finite(p) || !is_unit(q) || !is_finite(v) || !is_finite(spin) ||
            (!moving &&
             (settings.motion != Motion::fixed || dot(v, v) != 0 || dot(spin, spin) != 0)))
            throw std::invalid_argument("invalid rigid body settings");
        JPH::BodyCreationSettings desc(
            shape.GetPtr(), JPH::RVec3(p.x, p.y, p.z), JPH::Quat(q.x, q.y, q.z, q.w),
            moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
            moving ? moving_layer : fixed_layer);
        desc.mLinearVelocity  = vector(v);
        desc.mAngularVelocity = vector(spin);
        // Edges between triangles of smooth ground must not deflect what lands on them.
        desc.mEnhancedInternalEdgeRemoval = shape->MustBeStatic();
        auto id                           = system.GetBodyInterface().CreateAndAddBody(
            desc, moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        if (id.IsInvalid()) throw std::length_error("physics world is full");
        // Jolt recycles indices and has short sequence numbers. Keep engine references
        // unique across slot reuse, world deletion and simultaneous preview worlds.
        static std::atomic<std::uint64_t> next{1};
        auto& slot = slots[id.GetIndex()];
        slot       = {id, next.fetch_add(1, std::memory_order_relaxed)};
        return {id.GetIndex(), slot.ticket};
    }

    // Only awake bodies need a pull, so resting ones can stay asleep.
    void attract() {
        if (!pull.center) return;
        system.GetActiveBodies(JPH::EBodyType::RigidBody, awake);
        for (auto id : awake) {
            auto* body = system.GetBodyLockInterfaceNoLock().TryGetBody(id);
            if (!body || !body->IsDynamic()) continue;
            const float mass = 1 / body->GetMotionProperties()->GetInverseMass();
            body->AddForce(pull.at(body->GetCenterOfMassPosition()) * mass);
        }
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
        !is_finite(settings.gravity) || (settings.center && !is_finite(*settings.center)))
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
Body World::create(const Mesh& mesh, Vec3 position) {
    const auto piece = prepare(mesh, position);
    return create({&piece, 1});
}
Body World::create(std::span<const Piece> pieces) {
    if (pieces.empty()) throw std::invalid_argument("no ground pieces");
    // Offsets from a nearby origin are small enough for shared corners to match.
    const auto origin = pieces.front().position_;
    JPH::StaticCompoundShapeSettings all;
    for (const auto& piece : pieces) {
        if (!piece.data_) throw std::invalid_argument("invalid ground piece");
        all.AddShape(vector(piece.position_ + origin * -1), JPH::Quat::sIdentity(),
                     piece.data_->shape);
    }
    const BodySettings settings{.motion = Motion::fixed, .pose = {origin}};
    if (pieces.size() == 1) return impl_->create(pieces.front().data_->shape, settings);
    const auto shape = all.Create();
    if (shape.HasError()) throw std::invalid_argument(shape.GetError().c_str());
    return impl_->create(shape.Get(), settings);
}
Piece World::prepare(const Mesh& mesh, Vec3 position) const {
    if (!is_finite(position)) throw std::invalid_argument("invalid mesh position");
    if (mesh.indices.empty() || mesh.indices.size() % 3)
        throw std::invalid_argument("invalid mesh triangles");
    JPH::VertexList vertices;
    vertices.reserve(mesh.vertices.size());
    for (auto v : mesh.vertices) {
        if (!is_finite(v)) throw std::invalid_argument("invalid mesh vertex");
        vertices.push_back({v.x, v.y, v.z});
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(mesh.indices.size() / 3);
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (std::max({a, b, c}) >= vertices.size())
            throw std::invalid_argument("invalid mesh index");
        triangles.push_back({a, b, c});
    }
    const auto shape = JPH::MeshShapeSettings(std::move(vertices), std::move(triangles)).Create();
    if (shape.HasError()) throw std::invalid_argument(shape.GetError().c_str());
    Piece piece;
    piece.data_     = std::make_shared<Piece::Data>(Piece::Data{shape.Get()});
    piece.position_ = position;
    return piece;
}
std::optional<Pose> World::pose(Body body) const {
    if (!impl_->contains(body)) return std::nullopt;
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->system.GetBodyInterface().GetPositionAndRotation(impl_->slots[body.index_].id, p, q);
    return Pose{{float(p.GetX()), float(p.GetY()), float(p.GetZ())},
                {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
}
std::optional<Velocity> World::velocity(Body body) const {
    if (!impl_->contains(body)) return std::nullopt;
    JPH::Vec3 v, w;
    impl_->system.GetBodyInterface().GetLinearAndAngularVelocity(impl_->slots[body.index_].id, v,
                                                                 w);
    return Velocity{{v.GetX(), v.GetY(), v.GetZ()}, {w.GetX(), w.GetY(), w.GetZ()}};
}
bool World::remove(Body body) {
    if (!impl_->contains(body)) return false;
    impl_->destroy(impl_->slots[body.index_]);
    return true;
}

Character World::create_character(CharacterSettings settings) {
    const auto [position, height, half_width, step, slope, velocity] = settings;
    // Jolt disables slope rejection for angles very close to zero.
    if (!is_finite(position) || !is_finite(velocity) || !std::isfinite(height) ||
        !std::isfinite(half_width) || half_width <= 0 || height <= 0 || !std::isfinite(step) ||
        step < 0 || !std::isfinite(slope) || slope < 1 || slope >= 90)
        throw std::invalid_argument("invalid character settings");

    JPH::CharacterVirtualSettings desc;
    // A rounded foot can roll up corners substantially higher than the stair limit.
    desc.mCharacterPadding = .01f;
    // Around a center, sideways axes differ between worlds. A round base has none.
    if (impl_->pull.center)
        desc.mShape = new JPH::CylinderShape(height * .5f, half_width, 0.f);
    else
        desc.mShape = new JPH::BoxShape({half_width, height * .5f, half_width}, 0.f);
    if (impl_->solid_characters) {
        desc.mInnerBodyShape = desc.mShape;
        desc.mInnerBodyLayer = moving_layer;
    }
    // Planet ground is a mesh, whose inner edges would trip a flat base.
    desc.mEnhancedInternalEdgeRemoval = impl_->pull.center.has_value();
    desc.mShapeOffset                 = JPH::Vec3::sAxisY() * (height * .5f);
    desc.mSupportingVolume            = JPH::Plane(JPH::Vec3::sAxisY(), -half_width);
    desc.mMaxSlopeAngle               = JPH::DegreesToRadians(slope);
    static std::atomic<std::uint64_t> next{1};
    const auto ticket = next.fetch_add(1, std::memory_order_relaxed);
    const auto it =
        impl_->characters
            .try_emplace(ticket, desc, settings, impl_->pull, impl_->system, impl_->scratch)
            .first;
    if (impl_->solid_characters && it->second.character.GetInnerBodyID().IsInvalid()) {
        impl_->characters.erase(it);
        throw std::length_error("physics world is full");
    }
    return Character(ticket);
}

bool World::set_desired_velocity(Character character, Vec3 velocity) {
    auto it = impl_->characters.find(character.ticket_);
    if (it == impl_->characters.end()) return false;
    if (!is_finite(velocity) || (!impl_->pull.center && velocity.y != 0))
        throw std::invalid_argument("expected finite horizontal velocity");
    it->second.desired = velocity;
    return true;
}

bool World::set_vertical_motion(Character character, VerticalMotion motion) {
    auto it = impl_->characters.find(character.ticket_);
    if (it == impl_->characters.end()) return false;
    if (!std::isfinite(motion.delta_speed) || !std::isfinite(motion.buoyancy) ||
        !std::isfinite(motion.drag) || motion.buoyancy < 0 || motion.drag < 0)
        throw std::invalid_argument("invalid vertical motion");
    it->second.pending = motion;
    return true;
}

std::optional<CharacterState> World::character_state(Character character) const {
    auto it = impl_->characters.find(character.ticket_);
    if (it == impl_->characters.end()) return std::nullopt;
    return it->second.state;
}

bool World::remove_character(Character character) {
    return impl_->characters.erase(character.ticket_) != 0;
}

void World::step() {
    auto& w = *impl_;
    for (auto& [ticket, controller] : w.characters)
        controller.step(w.dt, w.pull, w.system, w.scratch);
    w.attract();
    if (w.system.Update(w.dt, 1, &w.scratch, &w.jobs) != JPH::EPhysicsUpdateError::None)
        throw std::runtime_error("physics update exceeded contact capacity");
}
}  // namespace engine::physics
