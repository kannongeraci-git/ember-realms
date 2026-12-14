#include "ember/Physics.h"
#include "ember/Log.h"
#include "ember/Mesh.h"

// Jolt.h must come first; it sets up the configuration every other Jolt header relies on.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>

namespace ember {

namespace {

// --- conversions -------------------------------------------------------------------------
JPH::Vec3 ToJ(glm::vec3 v) { return {v.x, v.y, v.z}; }
JPH::Quat ToJ(glm::quat q) { return {q.x, q.y, q.z, q.w}; }
glm::vec3 ToG(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
glm::quat ToG(JPH::QuatArg q) { return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }

// --- collision layers ----------------------------------------------------------------------
// Object layers say what collides with what; broad-phase layers group bodies into trees.
namespace Layers {
constexpr JPH::ObjectLayer NonMoving = 0;
constexpr JPH::ObjectLayer Moving = 1;
constexpr JPH::ObjectLayer Count = 2;
} // namespace Layers
namespace BroadLayers {
constexpr JPH::BroadPhaseLayer NonMoving(0);
constexpr JPH::BroadPhaseLayer Moving(1);
constexpr unsigned Count = 2;
} // namespace BroadLayers

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    unsigned GetNumBroadPhaseLayers() const override { return BroadLayers::Count; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return layer == Layers::NonMoving ? BroadLayers::NonMoving : BroadLayers::Moving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == BroadLayers::NonMoving ? "NonMoving" : "Moving";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad) const override {
        // Static things never need to test against other static things.
        return layer == Layers::Moving || broad == BroadLayers::Moving;
    }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == Layers::Moving || b == Layers::Moving;
    }
};

// Ignores one body (used so a raycast doesn't hit the thing firing it).
class IgnoreBody final : public JPH::BodyFilter {
public:
    explicit IgnoreBody(JPH::BodyID id) : m_id(id) {}
    bool ShouldCollide(const JPH::BodyID& id) const override { return id != m_id; }
    bool ShouldCollideLocked(const JPH::Body& body) const override { return body.GetID() != m_id; }

private:
    JPH::BodyID m_id;
};

// --- one-time Jolt setup (per process) ---------------------------------------------------
void JoltTrace(const char* fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    EMBER_TRACE("[Jolt] {}", buffer);
}

void InitJoltOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = JoltTrace;
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        EMBER_INFO("Jolt Physics initialised");
    });
}

struct CharacterData {
    JPH::Ref<JPH::CharacterVirtual> character;
    float verticalVelocity = 0.0f;
};

} // namespace

// --- Impl --------------------------------------------------------------------------------
struct Physics::Impl {
    BroadPhaseLayers broadPhaseLayers;
    ObjectVsBroadPhase objectVsBroadPhase;
    ObjectPairs objectPairs;
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobSystem;
    JPH::PhysicsSystem system;
    bool bodiesAddedSinceOptimize = false;

    JPH::BodyInterface& Bodies() { return system.GetBodyInterface(); }

    static JPH::BodyID IdOf(const RigidBodyComponent& rb) { return JPH::BodyID(rb.bodyId); }
};

Physics::Physics(World& world) : m_impl(std::make_unique<Impl>()), m_world(world) {
    InitJoltOnce();
    m_impl->tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);
    const int threads = std::max(1, int(std::thread::hardware_concurrency()) - 1);
    m_impl->jobSystem =
        std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
    m_impl->system.Init(65536, 0, 65536, 10240, m_impl->broadPhaseLayers, m_impl->objectVsBroadPhase,
                        m_impl->objectPairs);
    m_impl->system.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));

    // When an entity (or its component) goes away, take its body out of the simulation.
    auto& reg = m_world.Registry();
    reg.on_destroy<RigidBodyComponent>().connect<[](Physics& self, entt::registry& r, entt::entity e) {
        auto& rb = r.get<RigidBodyComponent>(e);
        if (rb.bodyId == std::numeric_limits<std::uint32_t>::max()) return;
        auto& bodies = self.m_impl->Bodies();
        const JPH::BodyID id(rb.bodyId);
        bodies.RemoveBody(id);
        bodies.DestroyBody(id);
        rb.bodyId = std::numeric_limits<std::uint32_t>::max();
    }>(*this);
}

Physics::~Physics() {
    // Any bodies still alive (World::Clear normally removed them already).
    for (auto [e, rb] : m_world.Registry().view<RigidBodyComponent>().each()) {
        if (rb.bodyId == std::numeric_limits<std::uint32_t>::max()) continue;
        m_impl->Bodies().RemoveBody(JPH::BodyID(rb.bodyId));
        m_impl->Bodies().DestroyBody(JPH::BodyID(rb.bodyId));
        rb.bodyId = std::numeric_limits<std::uint32_t>::max();
    }
    m_world.Registry().on_destroy<RigidBodyComponent>().disconnect(this);
}

namespace {

// Builds the Jolt shape for a collider, baking in the entity's world scale.
JPH::ShapeRefC MakeShape(const Collider& c, const glm::vec3& scale, const Mesh* mesh, const glm::mat4& world) {
    const glm::vec3 s = glm::abs(scale);
    switch (c.shape) {
        case Collider::Shape::Box: {
            const glm::vec3 he = glm::max(c.halfExtents * s, glm::vec3(0.01f));
            const float convexRadius = std::min({0.05f, he.x * 0.5f, he.y * 0.5f, he.z * 0.5f});
            return new JPH::BoxShape(ToJ(he), convexRadius);
        }
        case Collider::Shape::Sphere:
            return new JPH::SphereShape(std::max(c.radius * std::max({s.x, s.y, s.z}), 0.01f));
        case Collider::Shape::Capsule:
            return new JPH::CapsuleShape(std::max(c.halfHeight * s.y, 0.01f), std::max(c.radius * std::max(s.x, s.z), 0.01f));
        case Collider::Shape::Mesh: {
            if (!mesh || mesh->CpuIndices().size() < 3) return nullptr;
            // Static level geometry: bake the full world transform into the triangles.
            JPH::VertexList verts;
            verts.reserve(mesh->CpuPositions().size());
            for (const glm::vec3& p : mesh->CpuPositions()) {
                const glm::vec3 w = glm::vec3(world * glm::vec4(p, 1.0f));
                verts.push_back(JPH::Float3(w.x, w.y, w.z));
            }
            JPH::IndexedTriangleList tris;
            const auto& idx = mesh->CpuIndices();
            tris.reserve(idx.size() / 3);
            for (std::size_t i = 0; i + 2 < idx.size(); i += 3) tris.push_back(JPH::IndexedTriangle(idx[i], idx[i + 1], idx[i + 2], 0));
            JPH::MeshShapeSettings settings(std::move(verts), std::move(tris));
            auto result = settings.Create();
            if (result.HasError()) {
                EMBER_WARN("Mesh collider failed: {}", result.GetError().c_str());
                return nullptr;
            }
            return result.Get();
        }
    }
    return nullptr;
}

} // namespace

void Physics::Step(float dt) {
    auto& reg = m_world.Registry();
    auto& bodies = m_impl->Bodies();
    constexpr auto kNone = std::numeric_limits<std::uint32_t>::max();

    // 1. Create bodies for new RigidBodyComponents.
    for (auto [e, rb] : reg.view<RigidBodyComponent>().each()) {
        if (rb.bodyId != kNone) continue;
        Entity entity(e, &m_world);
        const glm::mat4 world = m_world.ComputeWorldMatrix(entity);
        glm::vec3 scale, position, skew;
        glm::quat rotation;
        glm::vec4 perspective;
        glm::decompose(world, scale, rotation, position, skew, perspective);

        const Mesh* mesh = nullptr;
        if (auto* mr = reg.try_get<MeshRendererComponent>(e)) mesh = mr->mesh.get();
        const bool isMesh = rb.collider.shape == Collider::Shape::Mesh;
        if (isMesh && rb.type != BodyType::Static) {
            EMBER_WARN("'{}': mesh colliders must be static; making it static", entity.Name());
            rb.type = BodyType::Static;
        }
        JPH::ShapeRefC shape = MakeShape(rb.collider, scale, mesh, world);
        if (!shape) {
            rb.bodyId = kNone - 1; // mark as "tried", don't retry every tick
            continue;
        }

        const JPH::EMotionType motion = rb.type == BodyType::Static    ? JPH::EMotionType::Static
                                        : rb.type == BodyType::Dynamic ? JPH::EMotionType::Dynamic
                                                                       : JPH::EMotionType::Kinematic;
        const JPH::ObjectLayer layer = rb.type == BodyType::Static ? Layers::NonMoving : Layers::Moving;
        JPH::BodyCreationSettings settings(shape, isMesh ? JPH::RVec3::sZero() : JPH::RVec3(ToJ(position)),
                                           isMesh ? JPH::Quat::sIdentity() : ToJ(glm::normalize(rotation)), motion, layer);
        settings.mFriction = rb.friction;
        settings.mRestitution = rb.restitution;
        settings.mLinearDamping = rb.linearDamping;
        settings.mAngularDamping = rb.angularDamping;
        settings.mUserData = static_cast<JPH::uint64>(entt::to_integral(e));
        if (rb.type == BodyType::Dynamic && rb.mass > 0.0f) {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = rb.mass;
        }
        const JPH::BodyID id = bodies.CreateAndAddBody(
            settings, rb.type == BodyType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        if (id.IsInvalid()) {
            EMBER_WARN("Out of physics bodies");
            rb.bodyId = kNone - 1;
            continue;
        }
        rb.bodyId = id.GetIndexAndSequenceNumber();
        m_impl->bodiesAddedSinceOptimize = true;
    }
    if (m_impl->bodiesAddedSinceOptimize) {
        m_impl->system.OptimizeBroadPhase(); // rebuild the acceleration trees after a big batch of adds
        m_impl->bodiesAddedSinceOptimize = false;
    }

    // 2. Kinematic bodies follow their transforms (animated platforms, doors...).
    for (auto [e, rb] : reg.view<RigidBodyComponent>().each()) {
        if (rb.type != BodyType::Kinematic || rb.bodyId >= kNone - 1) continue;
        const glm::mat4 w = m_world.ComputeWorldMatrix(Entity(e, &m_world));
        glm::vec3 scale, position, skew;
        glm::quat rotation;
        glm::vec4 perspective;
        glm::decompose(w, scale, rotation, position, skew, perspective);
        bodies.MoveKinematic(JPH::BodyID(rb.bodyId), ToJ(position), ToJ(glm::normalize(rotation)), dt);
    }

    // 3. Simulate.
    const auto start = std::chrono::steady_clock::now();
    m_impl->system.Update(dt, 1, m_impl->tempAllocator.get(), m_impl->jobSystem.get());
    m_stats.stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    // 4. Characters.
    const JPH::Vec3 gravity = m_impl->system.GetGravity();
    m_stats.characters = 0;
    for (auto [e, cc] : reg.view<CharacterControllerComponent>().each()) {
        Entity entity(e, &m_world);
        if (!cc.internal) {
            const float halfHeight = std::max(cc.height * 0.5f - cc.radius, 0.01f);
            JPH::Ref<JPH::CharacterVirtualSettings> s = new JPH::CharacterVirtualSettings();
            s->mShape = JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0, halfHeight + cc.radius, 0), JPH::Quat::sIdentity(),
                                                            new JPH::CapsuleShape(halfHeight, cc.radius))
                            .Create()
                            .Get(); // offset up so the entity position is the feet
            s->mMaxSlopeAngle = JPH::DegreesToRadians(cc.maxSlopeDegrees);
            s->mMaxStrength = cc.pushStrength;
            s->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -cc.radius); // bottom sphere counts as "feet"
            const glm::vec3 p = glm::vec3(m_world.ComputeWorldMatrix(entity)[3]);
            auto data = std::make_shared<CharacterData>();
            data->character = new JPH::CharacterVirtual(s, ToJ(p), JPH::Quat::sIdentity(),
                                                        static_cast<JPH::uint64>(entt::to_integral(e)), &m_impl->system);
            cc.internal = data;
        }
        auto& data = *static_cast<CharacterData*>(cc.internal.get());
        JPH::CharacterVirtual& ch = *data.character;
        ch.UpdateGroundVelocity();

        const bool grounded = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        float vertical = data.verticalVelocity;
        if (grounded && vertical <= 0.0f) vertical = ch.GetGroundVelocity().GetY(); // stand on moving things
        if (grounded && cc.jump) vertical = cc.jumpSpeed;
        cc.jump = false;
        vertical += gravity.GetY() * dt;

        const JPH::Vec3 ground = grounded ? ch.GetGroundVelocity() : JPH::Vec3::sZero();
        ch.SetLinearVelocity(JPH::Vec3(cc.moveVelocity.x + ground.GetX(), vertical, cc.moveVelocity.z + ground.GetZ()));

        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        update.mWalkStairsStepUp = JPH::Vec3(0, cc.stepHeight, 0);
        ch.ExtendedUpdate(dt, gravity, update, m_impl->system.GetDefaultBroadPhaseLayerFilter(Layers::Moving),
                          m_impl->system.GetDefaultLayerFilter(Layers::Moving), JPH::BodyFilter(), JPH::ShapeFilter(),
                          *m_impl->tempAllocator);

        data.verticalVelocity = ch.GetLinearVelocity().GetY();
        if (ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && data.verticalVelocity < 0.0f)
            data.verticalVelocity = 0.0f;
        cc.onGround = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        cc.velocity = ToG(ch.GetLinearVelocity());
        entity.Local().position = ToG(JPH::Vec3(ch.GetPosition()));
        ++m_stats.characters;
    }

    // 5. Dynamic bodies write their simulated pose back into the entity transform.
    m_stats.bodies = 0;
    for (auto [e, rb, t] : reg.view<RigidBodyComponent, TransformComponent>().each()) {
        if (rb.bodyId >= kNone - 1) continue;
        ++m_stats.bodies;
        if (rb.type != BodyType::Dynamic) continue;
        const JPH::BodyID id(rb.bodyId);
        if (!bodies.IsActive(id)) continue; // asleep: nothing moved
        JPH::RVec3 p;
        JPH::Quat q;
        bodies.GetPositionAndRotation(id, p, q);
        Entity entity(e, &m_world);
        if (Entity parent = entity.Parent()) { // express the world pose relative to the parent
            const glm::mat4 local = glm::inverse(m_world.ComputeWorldMatrix(parent)) *
                                    (glm::translate(glm::mat4(1.0f), ToG(JPH::Vec3(p))) * glm::mat4_cast(ToG(q)));
            t.local.position = glm::vec3(local[3]);
            t.local.rotation = glm::quat_cast(glm::mat3(local));
        } else {
            t.local.position = ToG(JPH::Vec3(p));
            t.local.rotation = ToG(q);
        }
    }
    m_stats.activeBodies = m_impl->system.GetNumActiveBodies(JPH::EBodyType::RigidBody);
}

std::optional<RaycastHit> Physics::Raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance, Entity ignore) {
    if (glm::dot(direction, direction) < 1e-12f) return std::nullopt;
    const glm::vec3 dir = glm::normalize(direction);
    JPH::RRayCast ray(ToJ(origin), ToJ(dir * maxDistance));
    JPH::RayCastResult result;

    JPH::BodyID ignoreId;
    if (ignore.Valid())
        if (auto* rb = ignore.TryGet<RigidBodyComponent>(); rb && rb->bodyId < std::numeric_limits<std::uint32_t>::max() - 1)
            ignoreId = JPH::BodyID(rb->bodyId);
    IgnoreBody filter(ignoreId);

    if (!m_impl->system.GetNarrowPhaseQuery().CastRay(ray, result, {}, {}, filter)) return std::nullopt;

    RaycastHit hit;
    hit.distance = result.mFraction * maxDistance;
    hit.point = origin + dir * hit.distance;
    JPH::BodyLockRead lock(m_impl->system.GetBodyLockInterface(), result.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& body = lock.GetBody();
        hit.normal = ToG(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, ToJ(hit.point)));
        hit.entity = Entity(static_cast<entt::entity>(body.GetUserData()), &m_world);
    }
    return hit;
}

namespace {
JPH::BodyID BodyOf(Entity e) {
    if (!e.Valid()) return {};
    auto* rb = e.TryGet<RigidBodyComponent>();
    if (!rb || rb->bodyId >= std::numeric_limits<std::uint32_t>::max() - 1) return {};
    return JPH::BodyID(rb->bodyId);
}
} // namespace

void Physics::AddImpulse(Entity e, glm::vec3 impulse) {
    if (auto id = BodyOf(e); !id.IsInvalid()) m_impl->Bodies().AddImpulse(id, ToJ(impulse));
}
void Physics::AddImpulse(Entity e, glm::vec3 impulse, glm::vec3 point) {
    if (auto id = BodyOf(e); !id.IsInvalid()) m_impl->Bodies().AddImpulse(id, ToJ(impulse), ToJ(point));
}
void Physics::SetLinearVelocity(Entity e, glm::vec3 v) {
    if (auto id = BodyOf(e); !id.IsInvalid()) m_impl->Bodies().SetLinearVelocity(id, ToJ(v));
}
glm::vec3 Physics::GetLinearVelocity(Entity e) {
    if (auto id = BodyOf(e); !id.IsInvalid()) return ToG(m_impl->Bodies().GetLinearVelocity(id));
    return glm::vec3(0.0f);
}

void Physics::Teleport(Entity e, glm::vec3 position, glm::quat rotation) {
    if (auto id = BodyOf(e); !id.IsInvalid()) {
        m_impl->Bodies().SetPositionAndRotation(id, ToJ(position), ToJ(rotation), JPH::EActivation::Activate);
        m_impl->Bodies().SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }
    if (auto* cc = e.TryGet<CharacterControllerComponent>(); cc && cc->internal) {
        auto& data = *static_cast<CharacterData*>(cc->internal.get());
        data.character->SetPosition(ToJ(position));
        data.character->SetLinearVelocity(JPH::Vec3::sZero());
        data.verticalVelocity = 0.0f;
    }
    e.Local().position = position;
    e.Local().rotation = rotation;
}

void Physics::SetGravity(glm::vec3 g) { m_impl->system.SetGravity(ToJ(g)); }
glm::vec3 Physics::GetGravity() const { return ToG(m_impl->system.GetGravity()); }

void Physics::AddMeshColliders(Entity root) {
    if (auto* mi = root.TryGet<ModelInstanceComponent>()) mi->meshColliders = true;
    auto add = [&](auto& self, Entity e) -> void {
        if (e.Has<MeshRendererComponent>() && !e.Has<RigidBodyComponent>())
            e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Mesh()));
        for (Entity c : e.Children()) self(self, c);
    };
    add(add, root);
}

} // namespace ember
