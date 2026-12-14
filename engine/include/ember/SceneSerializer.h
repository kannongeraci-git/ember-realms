#pragma once
// Saving and loading Worlds as JSON scene files.
//
//   SceneSerializer::Save(world, "saves/level1.json");   // writes to disk next to the .exe
//   SceneSerializer::Load(world, "saves/level1.json");   // clears the world, then rebuilds it
//
// What is saved: entity names, hierarchy and transforms; built-in meshes and their materials
// (parameters + texture paths); cameras, lights, rigid bodies, characters, audio sources;
// glTF model instances (by path, plus any components you added to their parts); scripts that
// have a TypeName (FlyCamera, ThirdPersonCamera, CharacterMovement, LuaScript); the environment.
//
// Your own components are saved once you register them:
//
//   SceneSerializer::RegisterComponent<SpinComponent>("Spin",
//       [](const SpinComponent& c, nlohmann::json& j) { j = {{"axis", ToJson(c.axis)}, {"speed", c.speed}}; },
//       [](const nlohmann::json& j, SpinComponent& c) { c.axis = Vec3FromJson(j["axis"]); c.speed = j["speed"]; });

#include "ember/World.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

// glm <-> JSON helpers (arrays of numbers)
nlohmann::json ToJson(const glm::vec2& v);
nlohmann::json ToJson(const glm::vec3& v);
nlohmann::json ToJson(const glm::vec4& v);
nlohmann::json ToJson(const glm::quat& q); // [w, x, y, z]
glm::vec2 Vec2FromJson(const nlohmann::json& j);
glm::vec3 Vec3FromJson(const nlohmann::json& j);
glm::vec4 Vec4FromJson(const nlohmann::json& j);
glm::quat QuatFromJson(const nlohmann::json& j);

class SceneSerializer {
public:
    static nlohmann::json ToJson(World& world);
    static bool FromJson(World& world, const nlohmann::json& scene); // clears the world first

    static bool Save(World& world, const std::filesystem::path& file);
    static bool Load(World& world, std::string_view assetPath);

    // One entity and everything under it (duplicate, copy/paste, prefabs).
    static nlohmann::json EntityToJson(World& world, Entity root);
    static Entity EntityFromJson(World& world, const nlohmann::json& prefab, Entity parent = {}); // appends

    // Registered components by name (the editor's inspector uses these).
    static std::vector<std::string> ComponentNames();
    static bool HasComponent(const std::string& name, Entity e);
    static void AddComponent(const std::string& name, Entity e); // default-constructed
    static void RemoveComponent(const std::string& name, Entity e);
    static bool ComponentToJson(const std::string& name, Entity e, nlohmann::json& out);
    static void ComponentFromJson(const std::string& name, Entity e, const nlohmann::json& in);
    static std::vector<std::string> ScriptTypeNames();

    // --- extension points ------------------------------------------------------------------
    template <typename T>
    static void RegisterComponent(std::string name, std::function<void(const T&, nlohmann::json&)> save,
                                  std::function<void(const nlohmann::json&, T&)> load) {
        ComponentCodec codec;
        codec.save = [save](Entity e, nlohmann::json& j) {
            if (const T* c = e.TryGet<T>()) {
                save(*c, j);
                return true;
            }
            return false;
        };
        codec.load = [load](Entity e, const nlohmann::json& j) {
            T c{};
            load(j, c);
            e.Add<T>(std::move(c));
        };
        codec.has = [](Entity e) { return e.Has<T>(); };
        codec.add = [](Entity e) { e.Add<T>(); };
        codec.remove = [](Entity e) { e.Remove<T>(); };
        AddComponentCodec(std::move(name), std::move(codec));
    }

    // A script type that can be re-created from a scene file (it must be default-constructible
    // and return `name` from TypeName()).
    template <typename S>
    static void RegisterScript(std::string name) {
        AddScriptFactory(std::move(name), [](Entity e) -> ScriptableEntity& { return e.AddScript<S>(); });
    }

    struct ComponentCodec {
        std::function<bool(Entity, nlohmann::json&)> save;
        std::function<void(Entity, const nlohmann::json&)> load;
        std::function<bool(Entity)> has;
        std::function<void(Entity)> add;
        std::function<void(Entity)> remove;
    };

private:
    static void AddComponentCodec(std::string name, ComponentCodec codec);
    static void AddScriptFactory(std::string name, std::function<ScriptableEntity&(Entity)> factory);
};

} // namespace ember
