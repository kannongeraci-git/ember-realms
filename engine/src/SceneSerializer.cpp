#include "ember/SceneSerializer.h"
#include "ember/Assets.h"
#include "ember/Audio.h"
#include "ember/Camera.h"
#include "ember/Controllers.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"
#include "ember/Material.h"
#include "ember/Mesh.h"
#include "ember/Model.h"
#include "ember/Particles.h"
#include "ember/Physics.h"
#include "ember/Scripting.h"
#include "ember/Texture.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <unordered_map>

namespace ember {

using json = nlohmann::json;

// --- glm helpers -------------------------------------------------------------------------
json ToJson(const glm::vec2& v) { return json::array({v.x, v.y}); }
json ToJson(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }
json ToJson(const glm::vec4& v) { return json::array({v.x, v.y, v.z, v.w}); }
json ToJson(const glm::quat& q) { return json::array({q.w, q.x, q.y, q.z}); }
glm::vec2 Vec2FromJson(const json& j) { return {j.at(0).get<float>(), j.at(1).get<float>()}; }
glm::vec3 Vec3FromJson(const json& j) { return {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()}; }
glm::vec4 Vec4FromJson(const json& j) {
    return {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>(), j.at(3).get<float>()};
}
glm::quat QuatFromJson(const json& j) {
    return glm::quat(j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>(), j.at(3).get<float>());
}

namespace {

constexpr int kFormatVersion = 1;

std::map<std::string, SceneSerializer::ComponentCodec>& ComponentCodecs() {
    static std::map<std::string, SceneSerializer::ComponentCodec> codecs;
    return codecs;
}
std::map<std::string, std::function<ScriptableEntity&(Entity)>>& ScriptFactories() {
    static std::map<std::string, std::function<ScriptableEntity&(Entity)>> factories;
    return factories;
}

void EnsureBuiltinScripts() {
    static bool done = false;
    if (done) return;
    done = true;
    SceneSerializer::RegisterScript<FlyCamera>("FlyCamera");
    SceneSerializer::RegisterScript<ThirdPersonCamera>("ThirdPersonCamera");
    SceneSerializer::RegisterScript<CharacterMovement>("CharacterMovement");
    SceneSerializer::RegisterScript<LuaScript>("LuaScript");
}

const char* BodyTypeName(BodyType t) {
    return t == BodyType::Static ? "static" : t == BodyType::Dynamic ? "dynamic" : "kinematic";
}
BodyType BodyTypeFrom(const std::string& s) {
    return s == "static" ? BodyType::Static : s == "kinematic" ? BodyType::Kinematic : BodyType::Dynamic;
}
const char* ShapeName(Collider::Shape s) {
    switch (s) {
        case Collider::Shape::Box: return "box";
        case Collider::Shape::Sphere: return "sphere";
        case Collider::Shape::Capsule: return "capsule";
        case Collider::Shape::Mesh: return "mesh";
    }
    return "box";
}
Collider::Shape ShapeFrom(const std::string& s) {
    if (s == "sphere") return Collider::Shape::Sphere;
    if (s == "capsule") return Collider::Shape::Capsule;
    if (s == "mesh") return Collider::Shape::Mesh;
    return Collider::Shape::Box;
}

// --- materials ---------------------------------------------------------------------------
json SaveMaterial(const Material& m) {
    json params = json::object();
    for (const auto& p : m.Params()) {
        std::visit(
            [&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, int>) params[p.name] = {{"int", v}};
                else if constexpr (std::is_same_v<T, float>) params[p.name] = {{"float", v}};
                else if constexpr (std::is_same_v<T, glm::vec2>) params[p.name] = {{"vec2", ToJson(v)}};
                else if constexpr (std::is_same_v<T, glm::vec3>) params[p.name] = {{"vec3", ToJson(v)}};
                else params[p.name] = {{"vec4", ToJson(v)}};
            },
            p.value);
    }
    json textures = json::object();
    for (const auto& t : m.Textures()) {
        const Texture* tex = Assets::Get(t.texture);
        if (!tex || tex->Name().find('#') != std::string::npos) continue; // embedded in a model: not reloadable alone
        textures[t.sampler] = {{"source", tex->Name()}, {"srgb", tex->Desc().srgb}};
    }
    return {{"name", m.Name()}, {"params", params}, {"textures", textures},
            {"doubleSided", m.state.doubleSided}, {"alphaTested", m.state.alphaTested}};
}

MaterialRef LoadMaterial(const json& j) {
    auto m = Material::CreateLit(j.value("name", std::string("material")));
    const json params = j.value("params", json::object()); // keep alive: items() only views it
    for (const auto& [name, v] : params.items()) {
        if (v.contains("int")) m->Set(name, v["int"].get<int>());
        else if (v.contains("float")) m->Set(name, v["float"].get<float>());
        else if (v.contains("vec2")) m->Set(name, Vec2FromJson(v["vec2"]));
        else if (v.contains("vec3")) m->Set(name, Vec3FromJson(v["vec3"]));
        else if (v.contains("vec4")) m->Set(name, Vec4FromJson(v["vec4"]));
    }
    const json textures = j.value("textures", json::object());
    for (const auto& [sampler, v] : textures.items())
        m->SetTexture(sampler, Assets::LoadTextureSource(v.at("source").get<std::string>(), v.value("srgb", true)));
    m->state.doubleSided = j.value("doubleSided", false);
    m->state.alphaTested = j.value("alphaTested", false);
    return m;
}

// --- particle emitters + animators ----------------------------------------------------------
json EmitterToJson(const ParticleEmitterComponent& e) {
    return {{"preset", e.preset},
            {"emitting", e.emitting},
            {"rate", e.rate},
            {"burstOnStart", e.burstOnStart},
            {"maxParticles", e.maxParticles},
            {"lifetime", {e.lifetimeMin, e.lifetimeMax}},
            {"spawnRadius", e.spawnRadius},
            {"spawnBox", ember::ToJson(e.spawnBox)},
            {"velocity", ember::ToJson(e.velocity)},
            {"spread", e.spread},
            {"speedVariation", e.speedVariation},
            {"gravity", ember::ToJson(e.gravity)},
            {"drag", e.drag},
            {"spin", e.spin},
            {"size", {e.sizeStart, e.sizeEnd}},
            {"sizeVariation", e.sizeVariation},
            {"colorStart", ember::ToJson(e.colorStart)},
            {"colorEnd", ember::ToJson(e.colorEnd)},
            {"intensity", e.intensity},
            {"blend", e.blend == ParticleEmitterComponent::Blend::Additive ? "additive" : "alpha"},
            {"shape", e.shape == ParticleEmitterComponent::Shape::Soft ? "soft"
                      : e.shape == ParticleEmitterComponent::Shape::Smoke ? "smoke" : "spark"},
            {"stretch", e.stretch}};
}

ParticleEmitterComponent EmitterFromJson(const json& j) {
    ParticleEmitterComponent e = ParticlePreset(j.value("preset", std::string("Custom")));
    e.emitting = j.value("emitting", e.emitting);
    e.rate = j.value("rate", e.rate);
    e.burstOnStart = j.value("burstOnStart", e.burstOnStart);
    e.maxParticles = j.value("maxParticles", e.maxParticles);
    if (j.contains("lifetime")) e.lifetimeMin = j["lifetime"][0], e.lifetimeMax = j["lifetime"][1];
    e.spawnRadius = j.value("spawnRadius", e.spawnRadius);
    if (j.contains("spawnBox")) e.spawnBox = Vec3FromJson(j["spawnBox"]);
    if (j.contains("velocity")) e.velocity = Vec3FromJson(j["velocity"]);
    e.spread = j.value("spread", e.spread);
    e.speedVariation = j.value("speedVariation", e.speedVariation);
    if (j.contains("gravity")) e.gravity = Vec3FromJson(j["gravity"]);
    e.drag = j.value("drag", e.drag);
    e.spin = j.value("spin", e.spin);
    if (j.contains("size")) e.sizeStart = j["size"][0], e.sizeEnd = j["size"][1];
    e.sizeVariation = j.value("sizeVariation", e.sizeVariation);
    if (j.contains("colorStart")) e.colorStart = Vec4FromJson(j["colorStart"]);
    if (j.contains("colorEnd")) e.colorEnd = Vec4FromJson(j["colorEnd"]);
    e.intensity = j.value("intensity", e.intensity);
    e.blend = j.value("blend", std::string("additive")) == "alpha" ? ParticleEmitterComponent::Blend::Alpha
                                                                     : ParticleEmitterComponent::Blend::Additive;
    const std::string shape = j.value("shape", std::string("soft"));
    e.shape = shape == "smoke" ? ParticleEmitterComponent::Shape::Smoke
            : shape == "spark" ? ParticleEmitterComponent::Shape::Spark : ParticleEmitterComponent::Shape::Soft;
    e.stretch = j.value("stretch", e.stretch);
    return e;
}

json AnimatorToJson(const AnimatorComponent& a) {
    json blend = json::array();
    for (const auto& p : a.blendSpace) blend.push_back({{"clip", p.clip}, {"value", p.value}});
    return {{"clip", a.clip}, {"speed", a.speed}, {"playing", a.playing}, {"loop", a.loop}, {"inPlace", a.inPlace},
            {"blendSpace", blend}, {"useBlendSpace", a.InBlendSpace()}, {"blendParameter", a.blendParameter}};
}

void AnimatorFromJson(AnimatorComponent& a, const json& j) {
    a.clip = j.value("clip", a.clip);
    a.speed = j.value("speed", a.speed);
    a.playing = j.value("playing", a.playing);
    a.loop = j.value("loop", a.loop);
    a.inPlace = j.value("inPlace", a.inPlace);
    a.blendParameter = j.value("blendParameter", a.blendParameter);
    a.blendSpace.clear();
    for (const json& p : j.value("blendSpace", json::array()))
        a.blendSpace.push_back({p.value("clip", std::string()), p.value("value", 0.0f)});
    if (j.value("useBlendSpace", false)) a.UseBlendSpace(0.0f);
}

// --- scripts + custom components (shared by entities and model-part overrides) -----------
void SaveExtras(Entity e, json& out) {
    if (auto* sc = e.TryGet<ScriptComponent>()) {
        json scripts = json::array();
        for (const auto& s : sc->scripts)
            if (const char* type = s->TypeName()) {
                json data = json::object();
                s->Save(data);
                scripts.push_back({{"type", type}, {"data", data}});
            }
        if (!scripts.empty()) out["scripts"] = scripts;
    }
    json comps = json::object();
    for (auto& [name, codec] : ComponentCodecs()) {
        json data;
        if (codec.save(e, data)) comps[name] = data;
    }
    if (!comps.empty()) out["components"] = comps;
}

void LoadExtras(Entity e, const json& in) {
    for (const auto& s : in.value("scripts", json::array())) {
        const std::string type = s.value("type", std::string());
        auto it = ScriptFactories().find(type);
        if (it == ScriptFactories().end()) {
            EMBER_WARN("Scene: unknown script type '{}' on '{}'", type, e.Name());
            continue;
        }
        it->second(e).Load(s.value("data", json::object()));
    }
    const json components = in.value("components", json::object());
    for (const auto& [name, data] : components.items()) {
        auto it = ComponentCodecs().find(name);
        if (it == ComponentCodecs().end()) {
            EMBER_WARN("Scene: unknown component '{}' on '{}' (register it with SceneSerializer::RegisterComponent)", name, e.Name());
            continue;
        }
        it->second.load(e, data);
    }
}

} // namespace

void SceneSerializer::AddComponentCodec(std::string name, ComponentCodec codec) { ComponentCodecs()[std::move(name)] = std::move(codec); }
std::vector<std::string> SceneSerializer::ComponentNames() {
    std::vector<std::string> names;
    for (const auto& [name, codec] : ComponentCodecs()) names.push_back(name);
    return names;
}
bool SceneSerializer::HasComponent(const std::string& name, Entity e) {
    auto it = ComponentCodecs().find(name);
    return it != ComponentCodecs().end() && it->second.has(e);
}
void SceneSerializer::AddComponent(const std::string& name, Entity e) {
    if (auto it = ComponentCodecs().find(name); it != ComponentCodecs().end()) it->second.add(e);
}
void SceneSerializer::RemoveComponent(const std::string& name, Entity e) {
    if (auto it = ComponentCodecs().find(name); it != ComponentCodecs().end()) it->second.remove(e);
}
bool SceneSerializer::ComponentToJson(const std::string& name, Entity e, json& out) {
    auto it = ComponentCodecs().find(name);
    return it != ComponentCodecs().end() && it->second.save(e, out);
}
void SceneSerializer::ComponentFromJson(const std::string& name, Entity e, const json& in) {
    if (auto it = ComponentCodecs().find(name); it != ComponentCodecs().end()) it->second.load(e, in);
}
std::vector<std::string> SceneSerializer::ScriptTypeNames() {
    EnsureBuiltinScripts();
    std::vector<std::string> names;
    for (const auto& [name, f] : ScriptFactories()) names.push_back(name);
    return names;
}

void SceneSerializer::AddScriptFactory(std::string name, std::function<ScriptableEntity&(Entity)> f) {
    ScriptFactories()[std::move(name)] = std::move(f);
}

// --- save ----------------------------------------------------------------------------------
namespace {
// Saves `roots` and their subtrees; parents always precede children.
json SaveEntities(World& /*world*/, const std::vector<Entity>& roots, json& materials) {
    json entities = json::array();
    std::unordered_map<const Material*, int> materialIndex;
    std::unordered_map<entt::entity, int> entityIndex;

    auto materialId = [&](const MaterialRef& m) {
        if (auto it = materialIndex.find(m.get()); it != materialIndex.end()) return it->second;
        const int id = int(materials.size());
        materials.push_back(SaveMaterial(*m));
        materialIndex[m.get()] = id;
        return id;
    };

    // Overrides on parts of a model instance (e.g. a Spin added to the truck's wheels).
    auto collectOverrides = [&](auto& self, Entity e, int rootIndex) -> void {
        for (Entity c : e.Children()) {
            json o = {{"overrideOf", rootIndex}, {"part", c.Name()}};
            SaveExtras(c, o);
            if (o.contains("scripts") || o.contains("components")) entities.push_back(o);
            self(self, c, rootIndex);
        }
    };

    auto save = [&](auto& self, Entity e, int parent) -> void {
        json j;
        j["name"] = e.Name();
        j["parent"] = parent;
        const Transform& t = e.Local();
        j["transform"] = {{"position", ember::ToJson(t.position)}, {"rotation", ember::ToJson(t.rotation)},
                          {"scale", ember::ToJson(t.scale)}};

        const auto* model = e.TryGet<ModelInstanceComponent>();
        if (model) j["model"] = {{"path", model->path}, {"meshColliders", model->meshColliders}};

        if (!model) {
            if (auto* mr = e.TryGet<MeshRendererComponent>(); mr && mr->mesh && mr->material) {
                if (mr->mesh->Source().empty())
                    EMBER_WARN("Scene: '{}' uses a mesh with no source; it won't be saved", e.Name());
                else
                    j["meshRenderer"] = {{"mesh", mr->mesh->Source()}, {"material", materialId(mr->material)}, {"visible", mr->visible}};
            }
            if (auto* rb = e.TryGet<RigidBodyComponent>()) {
                const Collider& c = rb->collider;
                j["rigidBody"] = {{"type", BodyTypeName(rb->type)},
                                  {"shape", ShapeName(c.shape)},
                                  {"halfExtents", ember::ToJson(c.halfExtents)},
                                  {"radius", c.radius},
                                  {"halfHeight", c.halfHeight},
                                  {"mass", rb->mass},
                                  {"friction", rb->friction},
                                  {"restitution", rb->restitution},
                                  {"linearDamping", rb->linearDamping},
                                  {"angularDamping", rb->angularDamping}};
            }
        }
        if (auto* cam = e.TryGet<CameraComponent>())
            j["camera"] = {{"fov", cam->fovDegrees}, {"near", cam->nearPlane}, {"far", cam->farPlane}, {"primary", cam->primary}};
        if (auto* l = e.TryGet<LightComponent>())
            j["light"] = {{"type", l->type == LightComponent::Type::Directional ? "directional" : "point"},
                          {"color", ember::ToJson(l->color)}, {"intensity", l->intensity}, {"range", l->range}};
        if (auto* l = e.TryGet<LightComponent>(); l && l->flicker > 0.0f) j["light"]["flicker"] = l->flicker;
        if (auto* pe = e.TryGet<ParticleEmitterComponent>()) j["particles"] = EmitterToJson(*pe);
        if (auto* an = e.TryGet<AnimatorComponent>(); an && model) j["animator"] = AnimatorToJson(*an);
        if (auto* cc = e.TryGet<CharacterControllerComponent>())
            j["character"] = {{"height", cc->height}, {"radius", cc->radius}, {"maxSlopeDegrees", cc->maxSlopeDegrees},
                              {"stepHeight", cc->stepHeight}, {"pushStrength", cc->pushStrength}, {"jumpSpeed", cc->jumpSpeed}};
        if (auto* a = e.TryGet<AudioSourceComponent>())
            j["audio"] = {{"clip", a->clip}, {"volume", a->volume}, {"loop", a->loop}, {"spatial", a->spatial},
                          {"playOnStart", a->playOnStart}, {"pitch", a->pitch}, {"minDistance", a->minDistance},
                          {"maxDistance", a->maxDistance}};
        SaveExtras(e, j);

        const int index = int(entities.size());
        entityIndex[e.Handle()] = index;
        entities.push_back(std::move(j));

        if (model) collectOverrides(collectOverrides, e, index); // the model rebuilds its own parts
        else
            for (Entity c : e.Children()) self(self, c, index);
    };

    // Roots in creation order, then depth-first: parents always precede their children.
    for (Entity r : roots) save(save, r, -1);
    return entities;
}
} // namespace

json SceneSerializer::ToJson(World& world) {
    EnsureBuiltinScripts();
    auto& reg = world.Registry();
    std::vector<Entity> roots;
    for (auto [e, name] : reg.view<NameComponent>(entt::exclude<ParentComponent>).each()) roots.emplace_back(e, &world);
    std::sort(roots.begin(), roots.end(), [](const Entity& a, const Entity& b) {
        return a.Get<NameComponent>().creationIndex < b.Get<NameComponent>().creationIndex;
    });

    json materials = json::array();
    json entities = SaveEntities(world, roots, materials);

    const Environment& env = world.environment;
    json environment = {{"skyZenith", ember::ToJson(env.skyZenith)},   {"skyHorizon", ember::ToJson(env.skyHorizon)},
                        {"groundColor", ember::ToJson(env.groundColor)}, {"ambientIntensity", env.ambientIntensity},
                        {"fogDensity", env.fogDensity},                {"exposure", env.exposure},
                        {"shadows", env.shadows},                      {"shadowDistance", env.shadowDistance}};

    return {{"ember_scene", kFormatVersion}, {"environment", environment}, {"materials", materials}, {"entities", entities}};
}

json SceneSerializer::EntityToJson(World& world, Entity root) {
    EnsureBuiltinScripts();
    json materials = json::array();
    json entities = SaveEntities(world, {root}, materials);
    return {{"ember_prefab", kFormatVersion}, {"materials", materials}, {"entities", entities}};
}

namespace {
// Creates the entities in `scene` (appending to the world). Returns the first root created.
Entity LoadEntities(World& world, const json& scene, Entity attachTo) {
    std::vector<MaterialRef> materials;
    for (const json& m : scene.value("materials", json::array())) materials.push_back(LoadMaterial(m));

    std::vector<Entity> created;
    for (const json& j : scene.value("entities", json::array())) {
        if (j.contains("overrideOf")) { // components added to a part of a model instance
            const int root = j["overrideOf"].get<int>();
            Entity part = root >= 0 && root < int(created.size()) ? created[std::size_t(root)].FindChild(j.value("part", "")) : Entity{};
            if (part) LoadExtras(part, j);
            created.emplace_back(); // keep indices aligned
            continue;
        }

        const int parentIndex = j.value("parent", -1);
        Entity parent = parentIndex >= 0 && parentIndex < int(created.size()) ? created[std::size_t(parentIndex)] : attachTo;
        const std::string name = j.value("name", std::string("Entity"));

        Entity e;
        if (j.contains("model")) {
            const std::string path = j["model"].value("path", std::string());
            if (auto model = Assets::LoadModel(path)) {
                e = world.Instantiate(*model, name, parent);
                if (j["model"].value("meshColliders", false)) world.GetPhysics().AddMeshColliders(e);
            } else {
                e = world.CreateEntity(name, parent); // keep the hierarchy even if the file is missing
            }
        } else {
            e = world.CreateEntity(name, parent);
        }
        created.push_back(e);

        const json& t = j.at("transform");
        e.Local().position = Vec3FromJson(t.at("position"));
        e.Local().rotation = QuatFromJson(t.at("rotation"));
        e.Local().scale = Vec3FromJson(t.at("scale"));

        if (j.contains("meshRenderer")) {
            const json& m = j["meshRenderer"];
            const int mi = m.value("material", -1);
            auto mesh = Assets::LoadMesh(m.value("mesh", std::string()));
            if (mesh && mi >= 0 && mi < int(materials.size())) {
                auto& mr = e.Add<MeshRendererComponent>(mesh, materials[std::size_t(mi)]);
                mr.visible = m.value("visible", true);
            }
        }
        if (j.contains("rigidBody")) {
            const json& r = j["rigidBody"];
            RigidBodyComponent rb;
            rb.type = BodyTypeFrom(r.value("type", std::string("dynamic")));
            rb.collider.shape = ShapeFrom(r.value("shape", std::string("box")));
            rb.collider.halfExtents = Vec3FromJson(r.at("halfExtents"));
            rb.collider.radius = r.value("radius", 0.5f);
            rb.collider.halfHeight = r.value("halfHeight", 0.5f);
            rb.mass = r.value("mass", 0.0f);
            rb.friction = r.value("friction", rb.friction);
            rb.restitution = r.value("restitution", rb.restitution);
            rb.linearDamping = r.value("linearDamping", rb.linearDamping);
            rb.angularDamping = r.value("angularDamping", rb.angularDamping);
            e.Add<RigidBodyComponent>(rb);
        }
        if (j.contains("camera")) {
            const json& c = j["camera"];
            e.Add<CameraComponent>(CameraComponent{c.value("fov", 60.0f), c.value("near", 0.05f), c.value("far", 500.0f),
                                                   c.value("primary", true)});
        }
        if (j.contains("light")) {
            const json& l = j["light"];
            LightComponent light;
            light.type = l.value("type", std::string("point")) == "directional" ? LightComponent::Type::Directional
                                                                                : LightComponent::Type::Point;
            light.color = Vec3FromJson(l.at("color"));
            light.intensity = l.value("intensity", 1.0f);
            light.range = l.value("range", 10.0f);
            light.flicker = l.value("flicker", 0.0f);
            e.Add<LightComponent>(light);
        }
        if (j.contains("particles")) e.Add<ParticleEmitterComponent>(EmitterFromJson(j["particles"]));
        if (j.contains("animator"))
            if (auto* an = e.TryGet<AnimatorComponent>()) AnimatorFromJson(*an, j["animator"]);
        if (j.contains("character")) {
            const json& c = j["character"];
            CharacterControllerComponent cc;
            cc.height = c.value("height", cc.height);
            cc.radius = c.value("radius", cc.radius);
            cc.maxSlopeDegrees = c.value("maxSlopeDegrees", cc.maxSlopeDegrees);
            cc.stepHeight = c.value("stepHeight", cc.stepHeight);
            cc.pushStrength = c.value("pushStrength", cc.pushStrength);
            cc.jumpSpeed = c.value("jumpSpeed", cc.jumpSpeed);
            e.Add<CharacterControllerComponent>(std::move(cc));
        }
        if (j.contains("audio")) {
            const json& a = j["audio"];
            AudioSourceComponent src;
            src.clip = a.value("clip", std::string());
            src.volume = a.value("volume", 1.0f);
            src.loop = a.value("loop", false);
            src.spatial = a.value("spatial", true);
            src.playOnStart = a.value("playOnStart", true);
            src.pitch = a.value("pitch", 1.0f);
            src.minDistance = a.value("minDistance", src.minDistance);
            src.maxDistance = a.value("maxDistance", src.maxDistance);
            e.Add<AudioSourceComponent>(std::move(src));
        }
        LoadExtras(e, j);
    }
    for (Entity e : created) if (e.Valid()) return e;
    return {};
}
} // namespace

bool SceneSerializer::FromJson(World& world, const json& scene) {
    EnsureBuiltinScripts();
    if (scene.value("ember_scene", 0) != kFormatVersion) {
        EMBER_ERROR("Not an Ember scene (or an unsupported version)");
        return false;
    }
    world.Clear();

    if (scene.contains("environment")) {
        const json& e = scene["environment"];
        Environment env;
        env.skyZenith = Vec3FromJson(e.at("skyZenith"));
        env.skyHorizon = Vec3FromJson(e.at("skyHorizon"));
        env.groundColor = Vec3FromJson(e.at("groundColor"));
        env.ambientIntensity = e.value("ambientIntensity", env.ambientIntensity);
        env.fogDensity = e.value("fogDensity", env.fogDensity);
        env.exposure = e.value("exposure", env.exposure);
        env.shadows = e.value("shadows", env.shadows);
        env.shadowDistance = e.value("shadowDistance", env.shadowDistance);
        world.environment = env;
    }

    LoadEntities(world, scene, {});
    EMBER_INFO("Scene loaded: {} entities", world.EntityCount());
    return true;
}

Entity SceneSerializer::EntityFromJson(World& world, const json& prefab, Entity parent) {
    EnsureBuiltinScripts();
    return LoadEntities(world, prefab, parent);
}

bool SceneSerializer::Save(World& world, const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::path target = file.is_absolute() ? file : fs::ExecutableDir() / file;
    if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::binary);
    if (!out) {
        EMBER_ERROR("Could not write scene {}", target.string());
        return false;
    }
    out << ToJson(world).dump(2);
    EMBER_INFO("Scene saved to {}", target.string());
    return true;
}

bool SceneSerializer::Load(World& world, std::string_view assetPath) {
    auto text = fs::ReadText(assetPath);
    if (!text) return false;
    json scene = json::parse(*text, nullptr, false);
    if (scene.is_discarded()) {
        EMBER_ERROR("Scene {} is not valid JSON", assetPath);
        return false;
    }
    return FromJson(world, scene);
}

} // namespace ember
