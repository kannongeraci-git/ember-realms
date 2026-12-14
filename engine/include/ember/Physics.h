#pragma once
// Rigid-body physics and character movement, powered by Jolt Physics.
//
// Add a RigidBodyComponent to an entity and it falls, collides and stacks. Physics runs on
// the fixed 60 Hz tick (World::FixedUpdate) and writes positions back into TransformComponent.
//
//   Entity box = world.CreateEntity("Box");
//   box.Local().position = {0, 5, 0};
//   box.Add<MeshRendererComponent>(cubeMesh, crateMat);
//   box.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box({0.5f, 0.5f, 0.5f}), 20.0f));
//
//   Entity floor = world.CreateEntity("Floor");
//   floor.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box({30, 0.5f, 30})));
//
//   if (auto hit = world.GetPhysics().Raycast(origin, direction, 100.0f))
//       world.GetPhysics().AddImpulse(hit->entity, direction * 50.0f, hit->point);
//
// Colliders are sized in the entity's local units; the entity's world scale is applied.

#include "ember/World.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

namespace ember {

enum class BodyType { Static, Dynamic, Kinematic };

struct Collider {
    enum class Shape { Box, Sphere, Capsule, Mesh };
    Shape shape = Shape::Box;
    glm::vec3 halfExtents{0.5f}; // Box
    float radius = 0.5f;         // Sphere, Capsule
    float halfHeight = 0.5f;     // Capsule: half the length of the straight middle part (along Y)

    static Collider Box(glm::vec3 halfExtents) { return {Shape::Box, halfExtents, 0.5f, 0.5f}; }
    static Collider Sphere(float radius) { return {Shape::Sphere, glm::vec3(radius), radius, 0.0f}; }
    static Collider Capsule(float halfHeight, float radius) { return {Shape::Capsule, glm::vec3(radius), radius, halfHeight}; }
    // Triangle mesh from the entity's MeshRendererComponent. Static bodies only (level geometry).
    static Collider Mesh() { return {Shape::Mesh, glm::vec3(0.0f), 0.0f, 0.0f}; }
};

struct RigidBodyComponent {
    BodyType type = BodyType::Dynamic;
    Collider collider;
    float mass = 0.0f;          // kg; 0 = computed from volume at the density of water
    float friction = 0.6f;
    float restitution = 0.1f;   // bounciness, 0..1
    float linearDamping = 0.05f;
    float angularDamping = 0.05f;

    static RigidBodyComponent Static(Collider c) { return {BodyType::Static, c}; }
    static RigidBodyComponent Dynamic(Collider c, float massKg = 0.0f) {
        RigidBodyComponent r{BodyType::Dynamic, c};
        r.mass = massKg;
        return r;
    }
    static RigidBodyComponent Kinematic(Collider c) { return {BodyType::Kinematic, c}; } // moved by its Transform

    // Managed by the physics system.
    std::uint32_t bodyId = std::numeric_limits<std::uint32_t>::max();
};

// A capsule that walks: slopes, stairs, jumping, standing on moving things, pushing boxes.
// Scripts set moveVelocity / jump; physics moves the entity (its position is the feet).
struct CharacterControllerComponent {
    float height = 1.8f;           // total, feet to head
    float radius = 0.35f;
    float maxSlopeDegrees = 50.0f; // steeper is a wall
    float stepHeight = 0.4f;       // stairs it can walk up
    float pushStrength = 1500.0f;  // N it can push dynamic bodies with
    float jumpSpeed = 5.5f;        // m/s

    // Input (set every frame by a script)
    glm::vec3 moveVelocity{0.0f};  // desired horizontal velocity, m/s, world space
    bool jump = false;             // consumed by the next physics step

    // Output (read-only)
    bool onGround = false;
    glm::vec3 velocity{0.0f};

    std::shared_ptr<void> internal; // the Jolt CharacterVirtual
};

struct RaycastHit {
    Entity entity;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f};
    float distance = 0.0f;
};

struct PhysicsStats {
    unsigned bodies = 0;
    unsigned activeBodies = 0; // awake, simulating
    unsigned characters = 0;
    double stepMs = 0.0;
};

class Physics {
public:
    explicit Physics(World& world);
    ~Physics();
    Physics(const Physics&) = delete;
    Physics& operator=(const Physics&) = delete;

    // Called by World::FixedUpdate: creates new bodies, moves kinematic ones, simulates,
    // moves characters, writes results back to transforms.
    void Step(float dt);

    std::optional<RaycastHit> Raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance, Entity ignore = {});

    void AddImpulse(Entity e, glm::vec3 impulse);                 // at the centre of mass
    void AddImpulse(Entity e, glm::vec3 impulse, glm::vec3 point); // at a world point (adds spin)
    void SetLinearVelocity(Entity e, glm::vec3 velocity);
    glm::vec3 GetLinearVelocity(Entity e);
    void Teleport(Entity e, glm::vec3 position, glm::quat rotation); // rigid bodies + characters

    void SetGravity(glm::vec3 gravity);
    glm::vec3 GetGravity() const;

    // Adds a static triangle-mesh collider to every entity under `root` that has a mesh.
    // Turns a loaded level (e.g. Sponza) into walkable ground and walls.
    void AddMeshColliders(Entity root);

    const PhysicsStats& Stats() const { return m_stats; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    World& m_world;
    PhysicsStats m_stats;
};

} // namespace ember
