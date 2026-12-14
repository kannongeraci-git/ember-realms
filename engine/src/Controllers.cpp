#include "ember/Controllers.h"
#include "ember/Animation.h"
#include "ember/Input.h"
#include "ember/Physics.h"
#include "ember/SceneSerializer.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace ember {

namespace {
Entity FindCamera(World& world) {
    for (auto [e, script] : world.View<ScriptComponent>().each())
        for (auto& s : script.scripts)
            if (dynamic_cast<ThirdPersonCamera*>(s.get())) return Entity(e, &world);
    return {};
}
ThirdPersonCamera* CameraScript(Entity cam) {
    if (!cam) return nullptr;
    for (auto& s : cam.Get<ScriptComponent>().scripts)
        if (auto* c = dynamic_cast<ThirdPersonCamera*>(s.get())) return c;
    return nullptr;
}
} // namespace

// --- ThirdPersonCamera ------------------------------------------------------------------
glm::vec3 ThirdPersonCamera::FlatForward() const {
    const float y = glm::radians(yaw);
    return {-std::sin(y), 0.0f, -std::cos(y)};
}
glm::vec3 ThirdPersonCamera::FlatRight() const {
    const float y = glm::radians(yaw);
    return {std::cos(y), 0.0f, -std::sin(y)};
}

void ThirdPersonCamera::Save(nlohmann::json& out) const {
    out = {{"target", m_target.Valid() ? m_target.Name() : m_targetName},
           {"distance", distance}, {"yaw", yaw}, {"pitch", pitch}, {"targetOffset", ToJson(targetOffset)}};
}
void ThirdPersonCamera::Load(const nlohmann::json& in) {
    m_targetName = in.value("target", std::string());
    m_target = {};
    distance = in.value("distance", distance);
    m_smoothedDistance = distance;
    yaw = in.value("yaw", yaw);
    pitch = in.value("pitch", pitch);
    if (in.contains("targetOffset")) targetOffset = Vec3FromJson(in["targetOffset"]);
}

void CharacterMovement::Save(nlohmann::json& out) const {
    out = {{"walkSpeed", walkSpeed}, {"runSpeed", runSpeed}, {"acceleration", acceleration}, {"turnSpeed", turnSpeed}};
}
void CharacterMovement::Load(const nlohmann::json& in) {
    walkSpeed = in.value("walkSpeed", walkSpeed);
    runSpeed = in.value("runSpeed", runSpeed);
    acceleration = in.value("acceleration", acceleration);
    turnSpeed = in.value("turnSpeed", turnSpeed);
}

void ThirdPersonCamera::OnUpdate(float dt) {
    if (!m_target.Valid() && !m_targetName.empty()) m_target = GetWorld().Find(m_targetName); // after loading
    if (!m_target.Valid()) return;

    if (inputEnabled) {
        if (Input::WasKeyPressed(SDL_SCANCODE_TAB)) m_lookToggled = !m_lookToggled;
        const bool looking = alwaysLook || m_lookToggled || Input::IsMouseDown(MouseButton::Right);
        if (looking != Input::IsRelativeMouse()) Input::SetRelativeMouse(looking);
        if (looking) {
            const glm::vec2 d = Input::MouseDelta();
            yaw -= d.x * lookSensitivity;
            pitch = std::clamp(pitch + d.y * lookSensitivity * (invertY ? -1.0f : 1.0f), -60.0f, 80.0f);
        }
    }
    if (float wheel = inputEnabled ? Input::ScrollDelta() : 0.0f; wheel != 0.0f)
        distance = std::clamp(distance * (wheel > 0 ? 0.85f : 1.0f / 0.85f), minDistance, maxDistance);

    const glm::vec3 pivot = m_target.Local().position + targetOffset;
    const float y = glm::radians(yaw), p = glm::radians(pitch);
    const glm::vec3 back{std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};

    // Don't let walls get between the camera and the player: pull in to whatever the ray hits.
    float wanted = distance;
    if (auto hit = GetWorld().GetPhysics().Raycast(pivot, back, distance, m_target)) wanted = std::max(hit->distance - 0.3f, 0.3f);
    // Pull in instantly (avoid clipping), ease back out smoothly.
    m_smoothedDistance = wanted < m_smoothedDistance ? wanted
                                                     : m_smoothedDistance + (wanted - m_smoothedDistance) * std::min(1.0f, dt * 5.0f);

    Transform& t = Self().Local();
    t.position = pivot + back * m_smoothedDistance;
    t.rotation = glm::quatLookAt(glm::normalize(-back), glm::vec3(0, 1, 0));
}

// --- CharacterMovement ------------------------------------------------------------------
void CharacterMovement::OnUpdate(float dt) {
    Entity self = Self();
    auto* cc = self.TryGet<CharacterControllerComponent>();
    if (!cc) return;

    ThirdPersonCamera* cam = CameraScript(FindCamera(GetWorld()));
    const glm::vec3 fwd = cam ? cam->FlatForward() : glm::vec3(0, 0, -1);
    const glm::vec3 right = cam ? cam->FlatRight() : glm::vec3(1, 0, 0);

    glm::vec3 wish(0.0f);
    bool running = false;
    if (inputEnabled) {
        auto key = [&](SDL_Scancode main, SDL_Scancode arrow) { return Input::IsKeyDown(main) || (arrowKeys && Input::IsKeyDown(arrow)); };
        if (key(SDL_SCANCODE_W, SDL_SCANCODE_UP)) wish += fwd;
        if (key(SDL_SCANCODE_S, SDL_SCANCODE_DOWN)) wish -= fwd;
        if (key(SDL_SCANCODE_D, SDL_SCANCODE_RIGHT)) wish += right;
        if (key(SDL_SCANCODE_A, SDL_SCANCODE_LEFT)) wish -= right;
        running = Input::IsKeyDown(SDL_SCANCODE_LSHIFT);
    }
    if (glm::dot(autopilot, autopilot) > 0.0f) {
        wish = glm::vec3(autopilot.x, 0.0f, autopilot.z);
        running = autopilotRun;
    }
    if (glm::dot(wish, wish) > 0.0f) wish = glm::normalize(wish);
    const float speed = running ? runSpeed : walkSpeed;

    // Ease toward the target velocity (less in the air, so jumps keep their momentum).
    const float accel = cc->onGround ? acceleration : acceleration * 0.3f;
    m_velocity += (wish * speed - m_velocity) * std::min(1.0f, accel * dt);
    cc->moveVelocity = m_velocity;
    if (inputEnabled && Input::WasKeyPressed(SDL_SCANCODE_SPACE)) cc->jump = true;
    if (m_knockUp > 0.0f) {
        cc->jump = true; // a hop, so the knock-back carries through the air
        m_knockUp = 0.0f;
    }

    // Turn the body to face where it's going.
    if (glm::dot(m_velocity, m_velocity) > 0.04f) {
        const glm::quat target = glm::quatLookAt(glm::normalize(m_velocity), glm::vec3(0, 1, 0));
        self.Local().rotation = glm::slerp(self.Local().rotation, target, std::min(1.0f, turnSpeed * dt));
    }

    // Locomotion animation: find an animator on this entity or below it (once), then feed it our speed.
    auto& reg = GetWorld().Registry();
    if (!m_searchedAnimator || (m_animated != entt::null && !reg.valid(m_animated))) {
        m_searchedAnimator = true;
        m_animated = entt::null;
        auto find = [&](auto& recurse, Entity e) -> void {
            if (m_animated != entt::null) return;
            if (e.Has<AnimatorComponent>()) {
                m_animated = e.Handle();
                return;
            }
            for (Entity c : e.Children()) recurse(recurse, c);
        };
        find(find, self);
    }
    if (m_animated != entt::null && reg.valid(m_animated)) {
        auto& anim = reg.get<AnimatorComponent>(m_animated);
        if (!anim.blendSpace.empty()) {
            anim.blendParameter = Speed();
            anim.UseBlendSpace(0.25f);
        }
    }
}

} // namespace ember
