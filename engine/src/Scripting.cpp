#include "ember/Scripting.h"
#include "ember/Audio.h"
#include "ember/FileSystem.h"
#include "ember/Input.h"
#include "ember/Log.h"
#include "ember/Animation.h"
#include "ember/Particles.h"
#include "ember/Physics.h"

#define SOL_ALL_SAFETIES_ON 1
#include <sol/sol.hpp>

#include <SDL.h>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <format>

namespace ember {

namespace {

World* g_world = nullptr; // the world whose scripts are running right now
std::unique_ptr<sol::state> g_lua;

// Makes sure Lua callbacks know which World they operate on.
struct WorldScope {
    World* previous;
    explicit WorldScope(World& w) : previous(g_world) { g_world = &w; }
    ~WorldScope() { g_world = previous; }
};

SDL_Scancode KeyFromName(const std::string& name) {
    if (name == "shift") return SDL_SCANCODE_LSHIFT;
    if (name == "ctrl") return SDL_SCANCODE_LCTRL;
    if (name == "alt") return SDL_SCANCODE_LALT;
    const SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str());
    if (sc == SDL_SCANCODE_UNKNOWN) EMBER_WARN("Lua: unknown key name '{}'", name);
    return sc;
}

MouseButton ButtonFromName(const std::string& name) {
    if (name == "right") return MouseButton::Right;
    if (name == "middle") return MouseButton::Middle;
    return MouseButton::Left;
}

double SecondsSinceStart() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void BindApi(sol::state& lua) {
    lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table, sol::lib::coroutine,
                       sol::lib::utf8, sol::lib::os);

    // --- vec3 ------------------------------------------------------------------------------
    lua.new_usertype<glm::vec3>(
        "vec3", sol::call_constructor, sol::constructors<glm::vec3(), glm::vec3(float), glm::vec3(float, float, float)>(),
        "x", &glm::vec3::x, "y", &glm::vec3::y, "z", &glm::vec3::z,
        sol::meta_function::addition, [](const glm::vec3& a, const glm::vec3& b) { return a + b; },
        sol::meta_function::subtraction, [](const glm::vec3& a, const glm::vec3& b) { return a - b; },
        sol::meta_function::multiplication,
        sol::overload([](const glm::vec3& a, float s) { return a * s; }, [](float s, const glm::vec3& a) { return a * s; },
                      [](const glm::vec3& a, const glm::vec3& b) { return a * b; }),
        sol::meta_function::division, [](const glm::vec3& a, float s) { return a / s; },
        sol::meta_function::unary_minus, [](const glm::vec3& a) { return -a; },
        sol::meta_function::equal_to, [](const glm::vec3& a, const glm::vec3& b) { return a == b; },
        sol::meta_function::to_string, [](const glm::vec3& a) { return std::format("vec3({:.3f}, {:.3f}, {:.3f})", a.x, a.y, a.z); },
        "length", [](const glm::vec3& a) { return glm::length(a); },
        "normalized", [](const glm::vec3& a) { return glm::dot(a, a) > 0.0f ? glm::normalize(a) : a; },
        "dot", [](const glm::vec3& a, const glm::vec3& b) { return glm::dot(a, b); },
        "cross", [](const glm::vec3& a, const glm::vec3& b) { return glm::cross(a, b); },
        "lerp", [](const glm::vec3& a, const glm::vec3& b, float t) { return glm::mix(a, b, t); });

    // --- Entity ----------------------------------------------------------------------------
    auto entityType = lua.new_usertype<Entity>(
        "Entity", sol::no_constructor,
        "name", sol::readonly_property([](const Entity& e) { return e.Valid() ? e.Name() : std::string(); }),
        "valid", [](const Entity& e) { return e.Valid(); },
        "position", sol::property([](const Entity& e) { return e.Local().position; },
                                  [](Entity& e, const glm::vec3& p) { e.Local().position = p; }),
        "scale", sol::property([](const Entity& e) { return e.Local().scale; },
                               [](Entity& e, const glm::vec3& s) { e.Local().scale = s; }),
        "world_position", sol::readonly_property([](Entity& e) { return glm::vec3(e.GetWorld().ComputeWorldMatrix(e)[3]); }),
        "forward", sol::readonly_property([](const Entity& e) { return e.Local().Forward(); }),
        "right", sol::readonly_property([](const Entity& e) { return e.Local().Right(); }),
        "up", sol::readonly_property([](const Entity& e) { return e.Local().Up(); }),
        "rotate", [](Entity& e, const glm::vec3& axis, float radians) { e.Local().Rotate(radians, axis); },
        "set_rotation", [](Entity& e, const glm::vec3& axis, float radians) {
            e.Local().rotation = glm::angleAxis(radians, glm::normalize(axis));
        },
        "look_at", [](Entity& e, const glm::vec3& target) {
            const glm::vec3 d = target - e.Local().position;
            if (glm::dot(d, d) > 1e-8f) e.Local().rotation = glm::quatLookAt(glm::normalize(d), glm::vec3(0, 1, 0));
        },
        "parent", [](const Entity& e) -> sol::optional<Entity> {
            if (Entity p = e.Parent()) return p;
            return sol::nullopt;
        },
        "find_child", [](const Entity& e, const std::string& n) -> sol::optional<Entity> {
            if (Entity c = e.FindChild(n)) return c;
            return sol::nullopt;
        },
        "destroy", [](Entity& e) { e.GetWorld().DestroyEntity(e); },
        "visible", sol::property(
                       [](const Entity& e) { auto* mr = e.TryGet<MeshRendererComponent>(); return mr && mr->visible; },
                       [](Entity& e, bool v) { if (auto* mr = e.TryGet<MeshRendererComponent>()) mr->visible = v; }),
        "light_intensity", sol::property(
                               [](const Entity& e) { auto* l = e.TryGet<LightComponent>(); return l ? l->intensity : 0.0f; },
                               [](Entity& e, float v) { if (auto* l = e.TryGet<LightComponent>()) l->intensity = v; }),
        "light_color", sol::property(
                           [](const Entity& e) { auto* l = e.TryGet<LightComponent>(); return l ? l->color : glm::vec3(0.0f); },
                           [](Entity& e, const glm::vec3& c) { if (auto* l = e.TryGet<LightComponent>()) l->color = c; }),
        "velocity", sol::property([](Entity& e) { return e.GetWorld().GetPhysics().GetLinearVelocity(e); },
                                  [](Entity& e, const glm::vec3& v) { e.GetWorld().GetPhysics().SetLinearVelocity(e, v); }),
        sol::meta_function::equal_to, [](const Entity& a, const Entity& b) { return a == b; },
        sol::meta_function::to_string, [](const Entity& e) { return "Entity(" + (e.Valid() ? e.Name() : std::string("invalid")) + ")"; });

    // Animation (an AnimatorComponent on the entity or a model below it) and particles (ParticleEmitterComponent).
    static auto animatorOf = [](const Entity& e) -> AnimatorComponent* {
        if (!e.Valid()) return nullptr;
        if (auto* a = e.TryGet<AnimatorComponent>()) return a;
        for (Entity c : e.Children())
            if (auto* a = c.TryGet<AnimatorComponent>()) return a;
        return nullptr;
    };
    entityType["play_animation"] = [](Entity& e, const std::string& clip, sol::optional<float> fade) {
        if (auto* a = animatorOf(e)) a->Play(clip, fade.value_or(0.2f));
    };
    entityType["animation"] = sol::readonly_property([](const Entity& e) {
        auto* a = animatorOf(e);
        return a ? a->CurrentClip() : std::string();
    });
    entityType["animation_speed"] = sol::property(
        [](const Entity& e) { auto* a = animatorOf(e); return a ? a->speed : 0.0f; },
        [](Entity& e, float v) { if (auto* a = animatorOf(e)) a->speed = v; });
    entityType["animation_blend"] = sol::property( // the blend-space parameter (e.g. speed)
        [](const Entity& e) { auto* a = animatorOf(e); return a ? a->blendParameter : 0.0f; },
        [](Entity& e, float v) {
            if (auto* a = animatorOf(e)) {
                a->blendParameter = v;
                a->UseBlendSpace();
            }
        });
    entityType["emit"] = [](Entity& e, int count) {
        if (auto* p = e.TryGet<ParticleEmitterComponent>()) p->Burst(count);
    };
    entityType["emitting"] = sol::property(
        [](const Entity& e) { auto* p = e.TryGet<ParticleEmitterComponent>(); return p && p->emitting; },
        [](Entity& e, bool v) { if (auto* p = e.TryGet<ParticleEmitterComponent>()) p->emitting = v; });

    // --- world -----------------------------------------------------------------------------
    sol::table world = lua.create_named_table("world");
    world.set_function("find", [](const std::string& name) -> sol::optional<Entity> {
        if (!g_world) return sol::nullopt;
        if (Entity e = g_world->Find(name)) return e;
        return sol::nullopt;
    });
    world.set_function("entity_count", []() { return g_world ? g_world->EntityCount() : std::size_t(0); });

    // --- input -----------------------------------------------------------------------------
    sol::table input = lua.create_named_table("input");
    input.set_function("key_down", [](const std::string& k) { return Input::IsKeyDown(KeyFromName(k)); });
    input.set_function("key_pressed", [](const std::string& k) { return Input::WasKeyPressed(KeyFromName(k)); });
    input.set_function("key_released", [](const std::string& k) { return Input::WasKeyReleased(KeyFromName(k)); });
    input.set_function("mouse_down", [](const std::string& b) { return Input::IsMouseDown(ButtonFromName(b)); });
    input.set_function("mouse_pressed", [](const std::string& b) { return Input::WasMousePressed(ButtonFromName(b)); });

    // --- physics ---------------------------------------------------------------------------
    sol::table physics = lua.create_named_table("physics");
    physics.set_function("raycast", [](sol::this_state s, const glm::vec3& origin, const glm::vec3& dir, float maxDist,
                                       sol::optional<Entity> ignore) -> sol::object {
        if (!g_world) return sol::make_object(s, sol::lua_nil);
        auto hit = g_world->GetPhysics().Raycast(origin, dir, maxDist, ignore.value_or(Entity{}));
        if (!hit) return sol::make_object(s, sol::lua_nil);
        sol::state_view lua(s);
        sol::table t = lua.create_table();
        if (hit->entity.Valid()) t["entity"] = hit->entity;
        t["point"] = hit->point;
        t["normal"] = hit->normal;
        t["distance"] = hit->distance;
        return t;
    });
    physics.set_function("impulse", sol::overload(
        [](Entity& e, const glm::vec3& j) { e.GetWorld().GetPhysics().AddImpulse(e, j); },
        [](Entity& e, const glm::vec3& j, const glm::vec3& at) { e.GetWorld().GetPhysics().AddImpulse(e, j, at); }));

    // --- audio -----------------------------------------------------------------------------
    sol::table audio = lua.create_named_table("audio");
    audio.set_function("play", [](const std::string& clip, sol::optional<float> vol, sol::optional<float> pitch) {
        Audio::Play(clip, vol.value_or(1.0f), pitch.value_or(1.0f));
    });
    audio.set_function("play_at", [](const std::string& clip, const glm::vec3& p, sol::optional<float> vol, sol::optional<float> pitch) {
        Audio::PlayAt(clip, p, vol.value_or(1.0f), pitch.value_or(1.0f));
    });

    // --- misc ------------------------------------------------------------------------------
    lua.set_function("time", &SecondsSinceStart);
    lua.set_function("log", [](sol::variadic_args va, sol::this_state s) {
        sol::state_view lua(s);
        sol::protected_function tostring = lua["tostring"];
        std::string msg;
        for (auto v : va) {
            if (!msg.empty()) msg += ' ';
            sol::protected_function_result r = tostring(v);
            msg += r.valid() ? r.get<std::string>() : std::string("?");
        }
        EMBER_INFO("[lua] {}", msg);
    });
}

sol::state& Lua() {
    if (!g_lua) {
        g_lua = std::make_unique<sol::state>();
        BindApi(*g_lua);
        EMBER_INFO("Lua {}.{} ready", LUA_VERSION_MAJOR, LUA_VERSION_MINOR);
    }
    return *g_lua;
}

sol::object ToLua(sol::state& lua, const ScriptValue& v) {
    return std::visit([&](const auto& x) { return sol::make_object(lua, x); }, v);
}

} // namespace

// --- LuaScript ---------------------------------------------------------------------------
struct LuaScript::Impl {
    sol::environment env;
    sol::table self;
    sol::protected_function onCreate, onUpdate, onFixedUpdate, onDestroy;
};

LuaScript::LuaScript(std::string path) : m_impl(std::make_unique<Impl>()), m_path(std::move(path)) {}
LuaScript::~LuaScript() = default;

bool LuaScript::Reload() {
    WorldScope scope(GetWorld());
    sol::state& lua = Lua();
    m_failed = false;

    auto code = fs::ReadText(m_path);
    if (!code) {
        m_failed = true;
        return false;
    }
    // A fresh environment: globals the script defines stay private to it, but it can still
    // read everything in the shared API (vec3, world, input...).
    sol::environment env(lua, sol::create, lua.globals());
    auto result = lua.safe_script(*code, env, sol::script_pass_on_error, "@" + m_path);
    if (!result.valid()) {
        sol::error err = result;
        EMBER_ERROR("Lua error in {}: {}", m_path, err.what());
        m_failed = true;
        return false;
    }
    m_impl->env = env;
    m_impl->onCreate = env["on_create"];
    m_impl->onUpdate = env["on_update"];
    m_impl->onFixedUpdate = env["on_fixed_update"];
    m_impl->onDestroy = env["on_destroy"];

    if (!m_impl->self.valid()) {
        m_impl->self = lua.create_table();
        m_impl->self["entity"] = Self();
        for (const auto& [name, value] : properties) m_impl->self[name] = ToLua(lua, value);
    }
    return true;
}

namespace {
template <typename... Args>
bool Call(sol::protected_function& fn, const std::string& path, const char* what, Args&&... args) {
    if (!fn.valid()) return true;
    auto r = fn(std::forward<Args>(args)...);
    if (!r.valid()) {
        sol::error err = r;
        EMBER_ERROR("Lua error in {} ({}): {}  -- script paused; fix it and press F5", path, what, err.what());
        return false;
    }
    return true;
}
} // namespace

void LuaScript::OnCreate() {
    if (!Reload()) return;
    WorldScope scope(GetWorld());
    m_created = true;
    if (!Call(m_impl->onCreate, m_path, "on_create", m_impl->self)) m_failed = true;
}

void LuaScript::OnUpdate(float dt) {
    if (m_failed || !m_created) return;
    WorldScope scope(GetWorld());
    if (!Call(m_impl->onUpdate, m_path, "on_update", m_impl->self, dt)) m_failed = true;
}

void LuaScript::OnFixedUpdate(float dt) {
    if (m_failed || !m_created) return;
    WorldScope scope(GetWorld());
    if (!Call(m_impl->onFixedUpdate, m_path, "on_fixed_update", m_impl->self, dt)) m_failed = true;
}

void LuaScript::OnDestroy() {
    if (m_failed || !m_created || !g_lua) return;
    WorldScope scope(GetWorld());
    Call(m_impl->onDestroy, m_path, "on_destroy", m_impl->self);
}

void LuaScript::Save(nlohmann::json& out) const {
    out["path"] = m_path;
    nlohmann::json props = nlohmann::json::object();
    for (const auto& [name, value] : properties) std::visit([&](const auto& v) { props[name] = v; }, value);
    out["properties"] = props;
}

void LuaScript::Load(const nlohmann::json& in) {
    m_path = in.value("path", m_path);
    properties.clear();
    if (in.contains("properties"))
        for (const auto& [name, v] : in["properties"].items()) {
            if (v.is_boolean()) properties[name] = v.get<bool>();
            else if (v.is_number()) properties[name] = v.get<double>();
            else if (v.is_string()) properties[name] = v.get<std::string>();
        }
}

// --- Scripting ----------------------------------------------------------------------------
int Scripting::ReloadAll(World& world) {
    int count = 0, failed = 0;
    for (auto [e, sc] : world.View<ScriptComponent>().each())
        for (auto& s : sc.scripts)
            if (auto* lua = dynamic_cast<LuaScript*>(s.get())) {
                if (lua->Reload()) ++count;
                else ++failed;
            }
    if (count + failed > 0) EMBER_INFO("Reloaded {} Lua script(s), {} with errors", count, failed);
    return count;
}

bool Scripting::Run(World& world, const std::string& code) {
    WorldScope scope(world);
    auto r = Lua().safe_script(code, sol::script_pass_on_error, "=console");
    if (!r.valid()) {
        sol::error err = r;
        EMBER_ERROR("Lua: {}", err.what());
        return false;
    }
    return true;
}

} // namespace ember
