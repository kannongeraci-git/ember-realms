#pragma once
// Camera helpers for the ECS. A camera is an entity with a TransformComponent and a
// CameraComponent (see World.h). FlyCamera is a ready-made script that moves it.
//
//   Entity cam = world.CreateEntity("Camera");
//   cam.Add<CameraComponent>();
//   cam.AddScript<FlyCamera>(glm::vec3(0, 2, 6), -90.0f, -10.0f);
//
// Controls: hold right mouse (or press Tab to toggle) to look, WASD to move,
// Q/E down/up, Shift to go faster, mouse wheel to change speed.

#include "ember/World.h"

#include <glm/glm.hpp>

namespace ember {

class FlyCamera : public ScriptableEntity {
public:
    FlyCamera(glm::vec3 position = {0.0f, 1.5f, 5.0f}, float yawDegrees = -90.0f, float pitchDegrees = 0.0f)
        : yaw(yawDegrees), pitch(pitchDegrees), m_position(position) {}

    // Teleport (e.g. when switching scenes).
    void Place(glm::vec3 position, float yawDegrees, float pitchDegrees);

    float moveSpeed = 4.0f;         // units per second
    float lookSensitivity = 0.12f;  // degrees per pixel
    float yaw, pitch;               // degrees; yaw -90 looks down -Z

    void OnCreate() override;
    void OnUpdate(float dt) override;

    const char* TypeName() const override { return "FlyCamera"; }
    void Save(nlohmann::json& out) const override;
    void Load(const nlohmann::json& in) override;

private:
    void Apply();
    glm::vec3 m_position;
    bool m_lookToggled = false;
};

} // namespace ember
