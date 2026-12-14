#include "ember/World.h"
#include "ember/Animation.h"
#include "ember/Particles.h"
#include "ember/Audio.h"
#include "ember/Log.h"
#include "ember/Material.h"
#include "ember/Mesh.h"
#include "ember/Model.h"
#include "ember/Physics.h"
#include "ember/Profiler.h"
#include "ember/Renderer.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace ember {

// ---------------------------------------------------------------------------------------
// Entity
// ---------------------------------------------------------------------------------------
bool Entity::Valid() const { return m_world && m_world->m_registry.valid(m_handle); }

void Entity::SetParent(Entity parent) {
    auto& reg = m_world->m_registry;
    // Detach from the old parent
    if (auto* p = reg.try_get<ParentComponent>(m_handle)) {
        if (auto* kids = reg.try_get<ChildrenComponent>(p->parent)) std::erase(kids->children, m_handle);
        reg.remove<ParentComponent>(m_handle);
    }
    if (parent.Valid()) {
        // Refuse cycles (making an entity a child of its own descendant)
        for (Entity a = parent; a.Valid(); a = a.Parent())
            if (a.m_handle == m_handle) {
                EMBER_WARN("SetParent: '{}' cannot become a child of its own descendant", Name());
                return;
            }
        reg.emplace<ParentComponent>(m_handle, parent.m_handle);
        reg.get_or_emplace<ChildrenComponent>(parent.m_handle).children.push_back(m_handle);
    }
    m_world->m_hierarchyDirty = true;
}

Entity Entity::Parent() const {
    if (auto* p = TryGet<ParentComponent>()) return Entity(p->parent, m_world);
    return {};
}

std::vector<Entity> Entity::Children() const {
    std::vector<Entity> out;
    if (auto* c = TryGet<ChildrenComponent>())
        for (auto child : c->children) out.emplace_back(child, m_world);
    return out;
}

Entity Entity::FindChild(std::string_view name) const {
    for (Entity c : Children()) {
        if (c.Name() == name) return c;
        if (Entity found = c.FindChild(name)) return found;
    }
    return {};
}

// ---------------------------------------------------------------------------------------
// World
// ---------------------------------------------------------------------------------------
World::World() : m_physics(std::make_unique<Physics>(*this)) {}

World::~World() { Clear(); }

glm::mat4 World::ComputeWorldMatrix(Entity e) {
    glm::mat4 m = e.Local().Matrix();
    for (Entity p = e.Parent(); p.Valid(); p = p.Parent()) m = p.Local().Matrix() * m;
    return m;
}

Entity World::CreateEntity(std::string name, Entity parent) {
    Entity e(m_registry.create(), this);
    e.Add<NameComponent>(std::move(name), m_nextCreationIndex++);
    e.Add<TransformComponent>();
    if (parent) e.SetParent(parent);
    return e;
}

void World::DestroyEntity(Entity e) {
    if (e.Valid()) m_pendingDestroy.push_back(e.Handle());
}

void World::DestroyNow(entt::entity e) {
    if (!m_registry.valid(e)) return;
    if (auto* kids = m_registry.try_get<ChildrenComponent>(e)) {
        const auto children = kids->children; // copy: DestroyNow edits the list
        for (auto c : children) DestroyNow(c);
    }
    if (auto* sc = m_registry.try_get<ScriptComponent>(e))
        for (std::size_t i = 0; i < sc->scripts.size(); ++i)
            if (sc->created[i]) sc->scripts[i]->OnDestroy();
    Entity(e, this).SetParent({});
    m_registry.destroy(e);
    m_hierarchyDirty = true;
}

Entity World::Find(std::string_view name) {
    for (auto [e, n] : m_registry.view<NameComponent>().each())
        if (n.name == name) return Entity(e, this);
    return {};
}

void World::Clear() {
    for (auto [e, sc] : m_registry.view<ScriptComponent>().each())
        for (std::size_t i = 0; i < sc.scripts.size(); ++i)
            if (sc.created[i]) sc.scripts[i]->OnDestroy();
    m_registry.clear();
    m_pendingDestroy.clear();
    m_hierarchyOrder.clear();
    m_hierarchyDirty = true;
}

std::size_t World::EntityCount() { return m_registry.view<NameComponent>().size(); } // every entity has a name

void World::AddSystem(SystemPhase phase, std::string name, SystemFn fn) {
    m_systems.push_back({phase, std::move(name), std::move(fn)});
}

void World::RunScripts(bool fixed, float dt) {
    // Collect first: scripts may create or destroy entities while running.
    std::vector<entt::entity> targets;
    for (auto e : m_registry.view<ScriptComponent>()) targets.push_back(e);
    for (auto e : targets) {
        auto* sc = m_registry.try_get<ScriptComponent>(e);
        if (!sc) continue;
        for (std::size_t i = 0; i < sc->scripts.size(); ++i) {
            if (!sc->created[i]) {
                sc->created[i] = true;
                sc->scripts[i]->OnCreate();
            }
            if (fixed) sc->scripts[i]->OnFixedUpdate(dt);
            else sc->scripts[i]->OnUpdate(dt);
        }
    }
}

void World::FixedUpdate(float dt) {
    RunScripts(true, dt);
    for (auto& s : m_systems)
        if (s.phase == SystemPhase::FixedUpdate) s.fn(*this, dt);
    EMBER_PROFILE_SCOPE("Physics");
    m_physics->Step(dt);
}

void World::Update(float dt) {
    {
        EMBER_PROFILE_SCOPE("Scripts");
        RunScripts(false, dt);
    }
    {
        EMBER_PROFILE_SCOPE("Systems");
        for (auto& s : m_systems)
            if (s.phase == SystemPhase::Update) s.fn(*this, dt);
        for (auto& s : m_systems)
            if (s.phase == SystemPhase::LateUpdate) s.fn(*this, dt);
    }
    {
        EMBER_PROFILE_SCOPE("Animation");
        Animation::Update(*this, dt);
    }
    {
        EMBER_PROFILE_SCOPE("Transforms");
        UpdateTransforms();
    }
    Particles::Update(*this, dt);
    m_time += dt;
    {
        EMBER_PROFILE_SCOPE("Audio");
        if (Entity cam = PrimaryCamera()) {
            const glm::mat4& w = cam.Get<TransformComponent>().world;
            Audio::SetListener(glm::vec3(w[3]), glm::normalize(-glm::vec3(w[2])), glm::normalize(glm::vec3(w[1])));
        }
        for (auto [e, t, src] : m_registry.view<TransformComponent, AudioSourceComponent>().each()) {
            if (!src.started) {
                if (src.playOnStart) Audio::StartSource(src, t.WorldPosition());
            } else {
                Audio::UpdateSource(src, t.WorldPosition());
            }
        }
        Audio::Update();
    }

    if (!m_pendingDestroy.empty()) {
        auto pending = std::move(m_pendingDestroy);
        m_pendingDestroy.clear();
        for (auto e : pending) DestroyNow(e);
    }
}

void World::RefreshTransforms() { UpdateTransforms(); }

void World::UpdateEffects(float dt) {
    Animation::Update(*this, dt);
    UpdateTransforms();
    Particles::Update(*this, dt);
    m_time += dt;
}

void World::UpdateTransforms() {
    // 1. Roots: every entity without a parent. A tight loop over packed arrays.
    for (auto [e, t] : m_registry.view<TransformComponent>(entt::exclude<ParentComponent>).each())
        t.world = t.local.Matrix();

    // 2. Children, parents before children. The order only changes when the hierarchy does.
    if (m_hierarchyDirty) {
        m_hierarchyOrder.clear();
        std::vector<entt::entity> stack;
        for (auto [e, kids] : m_registry.view<ChildrenComponent>(entt::exclude<ParentComponent>).each())
            stack.insert(stack.end(), kids.children.begin(), kids.children.end());
        while (!stack.empty()) {
            const auto e = stack.back();
            stack.pop_back();
            m_hierarchyOrder.push_back(e);
            if (auto* kids = m_registry.try_get<ChildrenComponent>(e))
                stack.insert(stack.end(), kids->children.begin(), kids->children.end());
        }
        m_hierarchyDirty = false;
    }
    for (auto e : m_hierarchyOrder) {
        auto& t = m_registry.get<TransformComponent>(e);
        const auto& parent = m_registry.get<TransformComponent>(m_registry.get<ParentComponent>(e).parent);
        t.world = parent.world * t.local.Matrix();
    }
}

Entity World::PrimaryCamera() {
    for (auto [e, cam] : m_registry.view<CameraComponent>().each())
        if (cam.primary) return Entity(e, this);
    return {};
}

bool World::CameraMatrices(float aspectRatio, glm::mat4& view, glm::mat4& projection, glm::vec3& position) {
    Entity cam = PrimaryCamera();
    if (!cam) return false;
    const auto& c = cam.Get<CameraComponent>();
    const glm::mat4& w = cam.Get<TransformComponent>().world;
    // View = inverse of the camera's world matrix, with scale removed.
    const glm::mat4 rigid = glm::mat4(glm::vec4(glm::normalize(glm::vec3(w[0])), 0.0f),
                                      glm::vec4(glm::normalize(glm::vec3(w[1])), 0.0f),
                                      glm::vec4(glm::normalize(glm::vec3(w[2])), 0.0f), w[3]);
    view = glm::inverse(rigid);
    projection = glm::perspective(glm::radians(c.fovDegrees), aspectRatio, c.nearPlane, c.farPlane);
    position = glm::vec3(w[3]);
    return true;
}

void World::Render(float aspectRatio) {
    glm::mat4 view, projection;
    glm::vec3 position;
    if (!CameraMatrices(aspectRatio, view, projection, position)) {
        EMBER_WARN("World::Render: no entity with a primary CameraComponent");
        return;
    }
    RenderWithCamera(view, projection, position);
}

void World::RenderWithCamera(const glm::mat4& view, const glm::mat4& projection, glm::vec3 cameraPosition) {
    EMBER_PROFILE_SCOPE("Gather+Cull");
    SceneData scene;
    scene.skyZenith = environment.skyZenith;
    scene.skyHorizon = environment.skyHorizon;
    scene.groundColor = environment.groundColor;
    scene.ambientIntensity = environment.ambientIntensity;
    scene.fogDensity = environment.fogDensity;
    scene.exposure = environment.exposure;
    scene.shadows = environment.shadows;
    scene.shadowDistance = environment.shadowDistance;
    scene.lightColor = glm::vec3(0.0f);
    scene.view = view;
    scene.projection = projection;
    scene.cameraPosition = cameraPosition;

    bool haveSun = false;
    // The renderer shades with up to 8 point lights: use the ones that matter most here, i.e. those
    // whose reach comes closest to the camera (a far bonfire loses to the lantern next to you).
    static std::vector<std::pair<float, entt::entity>> candidates;
    candidates.clear();
    for (auto [e, t, light] : m_registry.view<TransformComponent, LightComponent>().each())
        if (light.type == LightComponent::Type::Point)
            candidates.emplace_back(glm::length(t.WorldPosition() - cameraPosition) - light.range, e);
    if (candidates.size() > std::size_t(Renderer::kMaxPointLights)) {
        std::partial_sort(candidates.begin(), candidates.begin() + Renderer::kMaxPointLights, candidates.end());
        candidates.resize(Renderer::kMaxPointLights);
    }
    auto chosen = [&](entt::entity e) {
        for (const auto& c : candidates)
            if (c.second == e) return true;
        return false;
    };
    for (auto [e, t, light] : m_registry.view<TransformComponent, LightComponent>().each()) {
        if (light.type == LightComponent::Type::Directional) {
            if (haveSun) continue; // one sun for now; the first one wins
            scene.lightDirection = glm::normalize(glm::mat3(t.world) * glm::vec3(0, 0, -1));
            scene.lightColor = light.color * light.intensity;
            haveSun = true;
        } else if (chosen(e) && int(scene.pointLights.size()) < Renderer::kMaxPointLights) {
            float intensity = light.intensity;
            if (light.flicker > 0.0f) { // a few out-of-step sines read as a flame
                const float s = float(m_time) * 9.0f + float(entt::to_integral(e)) * 1.7f;
                const float wobble = 0.5f + 0.25f * std::sin(s) + 0.15f * std::sin(s * 2.3f + 1.0f) + 0.1f * std::sin(s * 5.7f + 2.0f);
                intensity *= 1.0f - light.flicker * wobble;
            }
            scene.pointLights.push_back({t.WorldPosition(), light.color * intensity, light.range});
        }
    }
    Renderer::SetScene(scene);

    Animation::UpdateSkins(*this);
    for (auto [e, t, mr] : m_registry.view<TransformComponent, MeshRendererComponent>().each()) {
        if (!mr.visible || !mr.mesh || !mr.material) continue;
        const auto* skin = m_registry.try_get<SkinComponent>(e);
        if (skin && mr.mesh->Skinned() && !skin->palette.empty()) {
            // Culling sphere around the animated joints (the bind-pose bounds no longer apply).
            glm::vec3 lo(1e30f), hi(-1e30f);
            for (entt::entity j : skin->joints)
                if (const auto* jt = m_registry.valid(j) ? m_registry.try_get<TransformComponent>(j) : nullptr) {
                    lo = glm::min(lo, jt->WorldPosition());
                    hi = glm::max(hi, jt->WorldPosition());
                }
            const float scale = glm::length(glm::vec3(t.world[0]));
            const glm::vec4 bounds((lo + hi) * 0.5f, glm::length(hi - lo) * 0.5f + mr.mesh->BoundsRadius() * scale * 0.5f);
            Renderer::SubmitSkinned(*mr.mesh, *mr.material, t.world, skin->palette.data(), int(skin->palette.size()), bounds);
        } else {
            Renderer::Submit(*mr.mesh, *mr.material, t.world);
        }
    }
    Particles::Submit(*this, cameraPosition);
}

Entity World::Instantiate(const Model& model, std::string name, Entity parent) {
    Entity root = CreateEntity(name.empty() ? model.Name() : std::move(name), parent);
    root.Add<ModelInstanceComponent>(model.path);

    std::vector<entt::entity> nodeEntities(model.nodes.size(), entt::entity{entt::null});
    std::vector<std::pair<Entity, int>> skinned; // (mesh entity, skin index), wired up once every node exists
    auto make = [&](auto& self, int index, Entity under) -> void {
        const ModelNode& src = model.nodes[std::size_t(index)];
        Entity e = CreateEntity(src.name, under);
        e.Local() = src.local;
        nodeEntities[std::size_t(index)] = e.Handle();
        if (src.mesh >= 0) {
            const auto& prims = model.meshes[std::size_t(src.mesh)].primitives;
            for (std::size_t p = 0; p < prims.size(); ++p) {
                // One MeshRenderer per entity: extra primitives become child entities.
                Entity target = p == 0 ? e : CreateEntity(std::format("{}#{}", src.name, p), e);
                target.Add<MeshRendererComponent>(prims[p].mesh, prims[p].material);
                if (src.skin >= 0 && prims[p].mesh->Skinned()) skinned.emplace_back(target, src.skin);
            }
        }
        for (int c : src.children) self(self, c, e);
    };
    for (int r : model.roots) make(make, r, root);

    for (auto& [target, skinIndex] : skinned) {
        const Skin& skin = model.skins[std::size_t(skinIndex)];
        SkinComponent& sc = target.Add<SkinComponent>();
        for (int j : skin.joints) sc.joints.push_back(nodeEntities[std::size_t(j)]);
        sc.inverseBind = skin.inverseBind;
    }
    if (!model.animations.empty()) {
        AnimatorComponent& anim = root.Add<AnimatorComponent>();
        anim.clips = model.animations;
        anim.nodes = nodeEntities;
        anim.restPose.reserve(model.nodes.size());
        for (const ModelNode& n : model.nodes) anim.restPose.push_back(n.local);
    }
    return root;
}

} // namespace ember
