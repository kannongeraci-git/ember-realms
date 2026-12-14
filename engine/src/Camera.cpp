#include "ember/Camera.h"
#include "ember/Input.h"
#include "ember/SceneSerializer.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>

namespace ember {

void FlyCamera::Place(glm::vec3 position, float yawDegrees, float pitchDegrees) {
    m_position = position;
    yaw = yawDegrees;
    pitch = pitchDegrees;
    Apply();
}

void FlyCamera::OnCreate() { Apply(); }

void FlyCamera::Save(nlohmann::json& out) const {
    out = {{"position", ToJson(m_position)}, {"yaw", yaw}, {"pitch", pitch}, {"moveSpeed", moveSpeed}};
}
void FlyCamera::Load(const nlohmann::json& in) {
    m_position = Vec3FromJson(in.at("position"));
    yaw = in.value("yaw", yaw);
    pitch = in.value("pitch", pitch);
    moveSpeed = in.value("moveSpeed", moveSpeed);
}

void FlyCamera::Apply() {
    // Yaw around world up, then pitch around the camera's right axis.
    // The engine's cameras look down their local -Z, so yaw -90 (classic "look at -Z") maps to 0.
    const glm::quat qYaw = glm::angleAxis(glm::radians(-(yaw + 90.0f)), glm::vec3(0, 1, 0));
    const glm::quat qPitch = glm::angleAxis(glm::radians(pitch), glm::vec3(1, 0, 0));
    Entity self = Self();
    Transform& t = self.Local();
    t.position = m_position;
    t.rotation = glm::normalize(qYaw * qPitch);
}

void FlyCamera::OnUpdate(float dt) {
    if (Input::WasKeyPressed(SDL_SCANCODE_TAB)) m_lookToggled = !m_lookToggled;

    const bool looking = m_lookToggled || Input::IsMouseDown(MouseButton::Right);
    if (looking != Input::IsRelativeMouse()) Input::SetRelativeMouse(looking);

    if (looking) {
        const glm::vec2 d = Input::MouseDelta();
        yaw += d.x * lookSensitivity;
        pitch = std::clamp(pitch - d.y * lookSensitivity, -89.0f, 89.0f);
    }

    if (float wheel = Input::ScrollDelta(); wheel != 0.0f)
        moveSpeed = std::clamp(moveSpeed * (wheel > 0 ? 1.2f : 1.0f / 1.2f), 0.5f, 100.0f);

    Apply();
    Entity self = Self();
    const Transform& t = self.Local();
    glm::vec3 move(0.0f);
    if (Input::IsKeyDown(SDL_SCANCODE_W)) move += t.Forward();
    if (Input::IsKeyDown(SDL_SCANCODE_S)) move -= t.Forward();
    if (Input::IsKeyDown(SDL_SCANCODE_D)) move += t.Right();
    if (Input::IsKeyDown(SDL_SCANCODE_A)) move -= t.Right();
    if (Input::IsKeyDown(SDL_SCANCODE_E)) move += glm::vec3(0, 1, 0);
    if (Input::IsKeyDown(SDL_SCANCODE_Q)) move -= glm::vec3(0, 1, 0);

    if (glm::dot(move, move) > 0.0f) {
        const float boost = Input::IsKeyDown(SDL_SCANCODE_LSHIFT) ? 3.0f : 1.0f;
        m_position += glm::normalize(move) * moveSpeed * boost * dt;
        Apply();
    }
}

} // namespace ember
