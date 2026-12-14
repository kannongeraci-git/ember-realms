#pragma once
// Entity Component System, built on EnTT.
//
// An *entity* is just an ID. *Components* are plain data structs attached to it.
// *Systems* are functions that run over every entity that has a given set of components.
// Data of one component type sits contiguously in memory, so a system that touches
// 10,000 transforms streams through cache-friendly arrays instead of chasing pointers.
//
//   World world;
//   Entity crate = world.CreateEntity("Crate");
//   crate.Local().position = {0, 1, 0};
//   crate.Add<MeshRendererComponent>(cubeMesh, crateMaterial);
//
//   world.AddSystem(SystemPhase::Update, "Spin", [](World& w, float dt) {
//       for (auto [e, t, spin] : w.View<TransformComponent, SpinComponent>().each())
//           t.local.Rotate(spin.speed * dt, spin.axis);
//   });
//
// Frame order (World::FixedUpdate / Update / Render):
//   FixedUpdate: scripts.OnFixedUpdate -> FixedUpdate systems -> physics step (0..N times per frame)
//   Update:      scripts.OnUpdate -> Update systems -> LateUpdate systems -> animation (bone poses)
//                -> transform system (world matrices) -> particles -> audio -> deferred destroys
//   Render:      camera + light gathering -> skin palettes -> MeshRenderers + particles to the Renderer

#include "ember/Transform.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

class Mesh;
class Material;
class Model;
class World;
class Entity;
class ScriptableEntity;
class Physics;

// ---------------------------------------------------------------------------------------
// Built-in components
// ---------------------------------------------------------------------------------------

struct NameComponent {
    std::string name;
    std::uint64_t creationIndex = 0; // keeps scene files in a stable order
};

struct TransformComponent {
    Transform local;          // relative to the parent (or the world, for roots)
    glm::mat4 world{1.0f};    // written by the transform system every frame

    glm::vec3 WorldPosition() const { return glm::vec3(world[3]); }
};

// Hierarchy links. Use Entity::SetParent rather than editing these directly.
struct ParentComponent {
    entt::entity parent = entt::null;
};
struct ChildrenComponent {
    std::vector<entt::entity> children;
};

struct MeshRendererComponent {
    std::shared_ptr<Mesh> mesh;
    std::shared_ptr<Material> material;
    bool visible = true;
};

// Marks the root entity World::Instantiate created for a glTF model (scene files save the path).
struct ModelInstanceComponent {
    std::string path;
    bool meshColliders = false; // Physics::AddMeshColliders was applied to it
};

struct CameraComponent {
    float fovDegrees = 60.0f;
    float nearPlane = 0.05f;
    float farPlane = 500.0f;
    bool primary = true; // the first primary camera found renders the frame
};

struct LightComponent {
    enum class Type { Directional, Point };
    Type type = Type::Point;
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 10.0f; // point lights only
    float flicker = 0.0f; // 0..1: random brightness wobble, like a flame
};

// Native C++ behaviour attached to an entity. Lua scripting arrives in milestone 7.
class ScriptableEntity {
public:
    virtual ~ScriptableEntity() = default;
    virtual void OnCreate() {}
    virtual void OnUpdate(float /*dt*/) {}
    virtual void OnFixedUpdate(float /*dt*/) {}
    virtual void OnDestroy() {}

    // Scene files: a script that returns a registered type name is saved and restored
    // (see SceneSerializer::RegisterScript). nullptr = runtime-only, not saved.
    virtual const char* TypeName() const { return nullptr; }
    virtual void Save(nlohmann::json& /*out*/) const {}
    virtual void Load(const nlohmann::json& /*in*/) {}

protected:
    Entity Self() const;
    World& GetWorld() const { return *m_world; }
    template <typename T> T& Get() const;

private:
    friend class World;
    friend class Entity;
    entt::entity m_entity = entt::null;
    World* m_world = nullptr;
};

struct ScriptComponent {
    std::vector<std::unique_ptr<ScriptableEntity>> scripts;
    std::vector<bool> created;

    ScriptComponent() = default;
    ScriptComponent(ScriptComponent&&) noexcept = default; // move-only (scripts are owned)
    ScriptComponent& operator=(ScriptComponent&&) noexcept = default;
    ScriptComponent(const ScriptComponent&) = delete;
    ScriptComponent& operator=(const ScriptComponent&) = delete;
};

// ---------------------------------------------------------------------------------------
// Entity: a lightweight (id, world) handle with a friendly API. Copy it freely.
// ---------------------------------------------------------------------------------------
class Entity {
public:
    Entity() = default;
    Entity(entt::entity handle, World* world) : m_handle(handle), m_world(world) {}

    template <typename T, typename... Args> T& Add(Args&&... args);
    template <typename T> T& Get() const;
    template <typename T> T* TryGet() const;
    template <typename T> bool Has() const;
    template <typename T> void Remove();

    // Attach a C++ script; its OnCreate runs before its first update.
    template <typename S, typename... Args> S& AddScript(Args&&... args);

    Transform& Local() const { return Get<TransformComponent>().local; }
    const std::string& Name() const { return Get<NameComponent>().name; }

    void SetParent(Entity parent); // pass {} to detach
    Entity Parent() const;
    std::vector<Entity> Children() const;
    Entity FindChild(std::string_view name) const; // depth-first, excluding self

    bool Valid() const;
    explicit operator bool() const { return Valid(); }
    bool operator==(const Entity& o) const { return m_handle == o.m_handle && m_world == o.m_world; }

    entt::entity Handle() const { return m_handle; }
    World& GetWorld() const { return *m_world; }

private:
    entt::entity m_handle = entt::null;
    World* m_world = nullptr;
};

// ---------------------------------------------------------------------------------------
// World: owns every entity and runs the systems.
// ---------------------------------------------------------------------------------------
enum class SystemPhase { FixedUpdate, Update, LateUpdate };

// Sky, ambient light, fog, shadows and exposure for a World. The sun itself is an entity
// with a directional LightComponent (its rotation aims the light).
struct Environment {
    glm::vec3 skyZenith{0.09f, 0.22f, 0.55f};
    glm::vec3 skyHorizon{0.40f, 0.50f, 0.64f};
    glm::vec3 groundColor{0.12f, 0.11f, 0.10f};
    float ambientIntensity = 1.0f; // scales the sky and the ambient light it gives
    float fogDensity = 0.0f;       // fog fades toward the horizon colour
    float exposure = 1.0f;         // camera exposure before tone mapping
    bool shadows = true;
    float shadowDistance = 60.0f;
};

class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    Entity CreateEntity(std::string name = "Entity", Entity parent = {});
    void DestroyEntity(Entity e); // deferred to the end of Update; destroys children too
    Entity Find(std::string_view name);
    void Clear();

    // Copies a model's node hierarchy into entities that share its meshes and materials.
    Entity Instantiate(const Model& model, std::string name = "", Entity parent = {});

    using SystemFn = std::function<void(World&, float)>;
    void AddSystem(SystemPhase phase, std::string name, SystemFn fn);

    void FixedUpdate(float dt);
    void Update(float dt);
    void Render(float aspectRatio); // submits to the Renderer; call between BeginFrame and EndFrame
    // Same, but from any camera (the editor's own camera, a security monitor...).
    void RenderWithCamera(const glm::mat4& view, const glm::mat4& projection, glm::vec3 cameraPosition);
    // The primary camera's matrices; false if there is no camera.
    bool CameraMatrices(float aspectRatio, glm::mat4& view, glm::mat4& projection, glm::vec3& position);
    // Recompute world matrices without running scripts, systems or physics (editor while paused).
    void RefreshTransforms();
    // Animation + particles + transforms only: lets the editor preview effects without running the game.
    void UpdateEffects(float dt);
    double Time() const { return m_time; } // seconds of Update/UpdateEffects so far

    Entity PrimaryCamera();
    Environment environment;

    Physics& GetPhysics() { return *m_physics; }

    // World matrix computed from the local transforms up the parent chain, right now
    // (TransformComponent::world is only refreshed once per frame).
    glm::mat4 ComputeWorldMatrix(Entity e);

    template <typename... C, typename... Exclude>
    auto View(entt::exclude_t<Exclude...> exclude = entt::exclude_t{}) {
        return m_registry.view<C...>(exclude);
    }
    entt::registry& Registry() { return m_registry; }
    std::size_t EntityCount();

private:
    friend class Entity;
    void UpdateTransforms();
    void DestroyNow(entt::entity e);
    void RunScripts(bool fixed, float dt);

    struct System {
        SystemPhase phase;
        std::string name;
        SystemFn fn;
    };

    entt::registry m_registry;
    std::vector<System> m_systems;
    std::vector<entt::entity> m_pendingDestroy;
    std::vector<entt::entity> m_hierarchyOrder; // children in parent-before-child order
    bool m_hierarchyDirty = true;
    std::uint64_t m_nextCreationIndex = 0;
    double m_time = 0.0;
    std::unique_ptr<Physics> m_physics; // declared last: destroyed first, after Clear() emptied it
};

// ---------------------------------------------------------------------------------------
// Template implementations
// ---------------------------------------------------------------------------------------
template <typename T, typename... Args>
T& Entity::Add(Args&&... args) {
    return m_world->m_registry.emplace_or_replace<T>(m_handle, std::forward<Args>(args)...);
}
template <typename T> T& Entity::Get() const { return m_world->m_registry.get<T>(m_handle); }
template <typename T> T* Entity::TryGet() const { return m_world->m_registry.try_get<T>(m_handle); }
template <typename T> bool Entity::Has() const { return m_world->m_registry.all_of<T>(m_handle); }
template <typename T> void Entity::Remove() { m_world->m_registry.remove<T>(m_handle); }

template <typename S, typename... Args>
S& Entity::AddScript(Args&&... args) {
    auto& sc = m_world->m_registry.get_or_emplace<ScriptComponent>(m_handle);
    auto script = std::make_unique<S>(std::forward<Args>(args)...);
    script->m_entity = m_handle;
    script->m_world = m_world;
    S& ref = *script;
    sc.scripts.push_back(std::move(script));
    sc.created.push_back(false);
    return ref;
}

inline Entity ScriptableEntity::Self() const { return Entity(m_entity, m_world); }
template <typename T> T& ScriptableEntity::Get() const { return Self().Get<T>(); }

} // namespace ember
