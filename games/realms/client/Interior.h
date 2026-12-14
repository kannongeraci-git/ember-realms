// Ember Realms client: the inside of a building (the inn, the smith's). Like the battle screen it is
// its own little World: a room, its keeper, and our hero standing in it while the building's menu is up.
#pragma once

#include "../shared/Shared.h"
#include "Characters.h"

#include <ember/Ember.h>

namespace realms::client {

class Interior {
public:
    Interior(Place place, CharacterClass cls, Look look, const MaskArt& mask = MaskArt::Default(), Worn worn = {});
    Place Which() const { return m_place; }
    void Update(float dt);
    void Render(float aspectRatio) { m_world.Render(aspectRatio); }
    void Cheer(); // our hero celebrates (something was made, a night's sleep)

private:
    ember::Entity Put(const char* asset, glm::vec3 pos, float yaw = 0.0f, float scale = kScale);
    void Room(const char* floor);
    void Lamp(glm::vec3 pos, glm::vec3 color, float strength, bool flame);
    static constexpr float kScale = 0.8f; // the dungeon kit is built for bigger folk

    Place m_place;
    ember::World m_world;
    ember::Entity m_camera, m_hero, m_keeper;
    float m_cheer = 0.0f, m_clock = 0.0f;
};

} // namespace realms::client
