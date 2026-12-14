#pragma once
// Ready-made gameplay scripts for a third-person character.
//
//   Entity player = world.CreateEntity("Player");
//   player.Local().position = {0, 0, 10};
//   player.Add<CharacterControllerComponent>();
//   player.AddScript<CharacterMovement>();          // WASD relative to the camera, Space jumps
//
//   Entity cam = world.CreateEntity("Camera");
//   cam.Add<CameraComponent>();
//   cam.AddScript<ThirdPersonCamera>(player);       // orbits the player, won't clip into walls
//
// Controls: hold right mouse (or press Tab to toggle) to look, wheel to zoom,
// WASD to move, Shift to run, Space to jump.
//
// Animated characters: give the player (or any child of it) a model with an AnimatorComponent
// whose blendSpace maps speed to clips, e.g. {{"Idle", 0}, {"Walk", 2}, {"Run", 6}}. CharacterMovement
// feeds it the character's horizontal speed every frame.

#include "ember/World.h"

#include <glm/glm.hpp>

#include <string>

namespace ember {

class ThirdPersonCamera : public ScriptableEntity {
public:
    explicit ThirdPersonCamera(Entity target = {}) : m_target(target) {}

    float distance = 6.0f;
    float minDistance = 1.5f, maxDistance = 20.0f;
    float yaw = 0.0f;    // degrees around the target; 0 = camera behind (+Z of) the target
    float pitch = 20.0f; // degrees above the target
    float lookSensitivity = 0.15f;
    glm::vec3 targetOffset{0.0f, 1.5f, 0.0f}; // look at the head, not the feet
    bool alwaysLook = false;   // games: the mouse always steers the camera (no button needed)
    bool inputEnabled = true;  // false while a menu is open
    bool invertY = false;

    void OnUpdate(float dt) override;

    // Horizontal directions the player should move in for "forward" and "right".
    glm::vec3 FlatForward() const;
    glm::vec3 FlatRight() const;
    Entity Target() const { return m_target; }

    const char* TypeName() const override { return "ThirdPersonCamera"; }
    void Save(nlohmann::json& out) const override;
    void Load(const nlohmann::json& in) override; // the target is found again by name

private:
    Entity m_target;
    std::string m_targetName;
    bool m_lookToggled = false;
    float m_smoothedDistance = 6.0f;
};

class CharacterMovement : public ScriptableEntity {
public:
    float walkSpeed = 4.0f;
    float runSpeed = 8.0f;
    float acceleration = 12.0f; // how quickly velocity reaches the target speed (1/s)
    float turnSpeed = 10.0f;    // how quickly the body turns to face its movement
    bool inputEnabled = true;   // false while a menu is open (the character coasts to a stop)
    bool arrowKeys = false;     // also move with the arrow keys

    // Runtime (not saved): drive the character without input (tests, cut-scenes). Zero = use the keyboard.
    glm::vec3 autopilot{0.0f};
    bool autopilotRun = false;
    float Speed() const { return glm::length(glm::vec2(m_velocity.x, m_velocity.z)); }
    // Shove the character (knock-back): adds to its velocity, which then eases back to what the input wants.
    void Knockback(const glm::vec3& velocity) { m_velocity += glm::vec3(velocity.x, 0.0f, velocity.z); m_knockUp = velocity.y; }

    void OnUpdate(float dt) override;

    const char* TypeName() const override { return "CharacterMovement"; }
    void Save(nlohmann::json& out) const override;
    void Load(const nlohmann::json& in) override;

private:
    glm::vec3 m_velocity{0.0f};
    float m_knockUp = 0.0f;
    entt::entity m_animated = entt::null; // the entity whose animator shows the movement
    bool m_searchedAnimator = false;
};

} // namespace ember
