#pragma once
// Lua scripting (Lua 5.4 via sol2).
//
// A Lua script is a file that defines any of these functions:
//
//   function on_create(self) end            -- once, before the first update
//   function on_update(self, dt) end        -- every frame
//   function on_fixed_update(self, dt) end  -- every physics tick (60 Hz)
//   function on_destroy(self) end
//
// `self` is a table that keeps its contents between calls. self.entity is the entity the
// script is attached to; properties set from C++ or the scene file appear as self.<name>.
//
//   Entity drone = world.CreateEntity("Drone");
//   auto& s = drone.AddScript<LuaScript>("assets/scripts/drone.lua");
//   s.properties["radius"] = 6.0;
//
// Each script runs in its own environment, so two scripts can both define on_update.
// A script with an error logs it once and pauses; fix the file and press F5 to reload.
//
// The Lua API (see docs/LUA_API.md for the full list):
//   vec3(x, y, z), self.entity.position, entity:rotate(axis, radians), entity:destroy()
//   world.find(name), input.key_down("w"), input.key_pressed("space"), input.mouse_pressed("left")
//   physics.raycast(origin, dir, max) -> {entity, point, normal, distance} or nil
//   physics.impulse(entity, vec3), audio.play(clip, volume), audio.play_at(clip, vec3, volume)
//   time(), log(...)

#include "ember/World.h"

#include <map>
#include <memory>
#include <string>
#include <variant>

namespace ember {

using ScriptValue = std::variant<double, bool, std::string>;

class LuaScript : public ScriptableEntity {
public:
    explicit LuaScript(std::string path = {});
    ~LuaScript() override;

    std::map<std::string, ScriptValue> properties; // visible as self.<name>; saved in scene files

    void OnCreate() override;
    void OnUpdate(float dt) override;
    void OnFixedUpdate(float dt) override;
    void OnDestroy() override;

    const char* TypeName() const override { return "LuaScript"; }
    void Save(nlohmann::json& out) const override;
    void Load(const nlohmann::json& in) override;

    const std::string& Path() const { return m_path; }
    bool Reload(); // re-runs the file, keeps self (and its state)
    bool HasError() const { return m_failed; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::string m_path;
    bool m_failed = false;
    bool m_created = false;
};

class Scripting {
public:
    // Reloads every Lua script in the world from disk (bound to F5 in the Sandbox).
    static int ReloadAll(World& world);
    // Runs a snippet in the shared Lua state (debug console, tests). Returns false on error.
    static bool Run(World& world, const std::string& code);
};

} // namespace ember
