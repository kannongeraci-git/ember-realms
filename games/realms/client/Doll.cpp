#include "Doll.h"

#include <cstdlib>

#include "Characters.h"

namespace realms::client {

using namespace ember;

void Doll::Build() {
    Environment& env = m_world.environment;
    env.skyZenith = {0.13f, 0.12f, 0.16f};
    env.skyHorizon = {0.24f, 0.21f, 0.22f};
    env.groundColor = {0.12f, 0.1f, 0.09f};
    env.ambientIntensity = 0.85f;
    env.fogDensity = 0.0f;
    env.exposure = 1.0f;
    env.shadowDistance = 12.0f;
    Entity key = m_world.CreateEntity("Key"); // warm key light from the front left, cool rim from behind
    key.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(0.45f, -0.6f, -0.7f)), glm::vec3(0, 1, 0));
    key.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, glm::vec3(1.0f, 0.9f, 0.78f), 2.0f});
    m_hero = m_world.CreateEntity("Hero");
    m_camera = m_world.CreateEntity("DollCamera");
    auto& cam = m_camera.Add<CameraComponent>();
    cam.fovDegrees = 26.0f;
    cam.farPlane = 60.0f;
    const glm::vec3 eye(0.0f, 1.25f, 4.7f), at(0.0f, 0.93f, 0.0f);
    m_camera.Local().position = eye;
    m_camera.Local().rotation = glm::quatLookAt(glm::normalize(at - eye), glm::vec3(0, 1, 0));
    m_built = true;
}

void Doll::Dress(CharacterClass cls, Look look, const MaskArt& mask, Worn worn) {
    if (!m_built) Build();
    const std::string hex = mask.Hex();
    if (cls == m_cls && look == m_look && hex == m_mask && m_model) {
        if (!(worn == m_worn)) ApplyGear(m_model, cls, look, m_worn = worn); // (just the gear changed)
        return;
    }
    if (m_model) m_world.DestroyEntity(m_model);
    m_cls = cls, m_look = look, m_mask = hex, m_worn = worn;
    m_model = SpawnHero(m_world, cls, m_hero, look, &mask, worn);
    m_world.RefreshTransforms();
}

void Doll::Update(float dt) {
    // (testing: REALMS_DOLL_CLIP / REALMS_DOLL_T hold a clip at a moment)
    static const char* testClip = std::getenv("REALMS_DOLL_CLIP");
    if (testClip && m_model)
        if (auto* anim = m_model.TryGet<ember::AnimatorComponent>()) {
            if (anim->CurrentClip() != testClip) anim->Play(testClip, 0.0f);
            anim->speed = 0.0f;
            const char* t = std::getenv("REALMS_DOLL_T");
            anim->SetTime(t ? float(std::atof(t)) : 0.0f);
        }
    if (!m_built) return;
    static const float extra = [] { const char* e = std::getenv("REALMS_DOLL_TURN"); return e ? float(std::atof(e)) : 0.0f; }(); // (testing: turn it)
    m_hero.Local().rotation = glm::angleAxis(m_yaw + extra, glm::vec3(0, 1, 0));
    m_world.Update(dt);
}

void Doll::Render(float aspectRatio) {
    if (m_built) m_world.Render(aspectRatio);
}

} // namespace realms::client
