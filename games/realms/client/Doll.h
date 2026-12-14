// Ember Realms client: the hero on show in the inventory - their own little World (the hero, a light, a
// camera, a soft backdrop), drawn off-screen and shown in the menu as a picture, wearing what's equipped.
#pragma once

#include "../shared/Shared.h"
#include "Characters.h"

#include <ember/Ember.h>

namespace realms::client {

class Doll {
public:
    // Builds (or rebuilds, when anything shown changes) the hero.
    void Dress(CharacterClass cls, Look look, const MaskArt& mask, Worn worn);
    void Update(float dt);
    void Render(float aspectRatio);
    void Turn(float radians) { m_yaw += radians; } // (dragging the picture turns the hero)

private:
    void Build();

    ember::World m_world;
    ember::Entity m_hero, m_model, m_camera;
    bool m_built = false;
    float m_yaw = 3.14159f - 0.35f; // (facing us, turned a little)
    CharacterClass m_cls = CharacterClass::Knight;
    Look m_look = ~Look(0);
    std::string m_mask;
    Worn m_worn{0xFF, 0xFF, 0xFF};
};

} // namespace realms::client
