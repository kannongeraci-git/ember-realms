#include "Interior.h"

#include "Characters.h"

#include <glm/gtc/constants.hpp>

using namespace ember;

namespace realms::client {

namespace {
std::string Dungeon(const char* name) { return std::string("assets/dungeon/") + name + ".gltf.glb"; }
} // namespace

Entity Interior::Put(const char* asset, glm::vec3 pos, float yaw, float scale) {
    auto model = Assets::LoadModel(asset);
    if (!model) return {};
    Entity e = m_world.Instantiate(*model);
    e.Local().position = pos;
    e.Local().rotation = Yaw(yaw);
    e.Local().scale = glm::vec3(scale);
    return e;
}

// A room open to the front: 3 x 2 floor tiles, a back wall and two side walls.
void Interior::Room(const char* floor) {
    const float T = 4.0f * kScale; // one tile
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) Put(Dungeon(floor).c_str(), {float(i) * T, 0.0f, float(j) * T - T * 0.5f});
    const float back = -2.0f * T - 0.5f * kScale;
    for (int i = -1; i <= 1; ++i) {
        const char* piece = m_place == Place::Inn ? (i == 0 ? "wall_window_closed" : i < 0 ? "wall" : "wall_shelves") : (i == 0 ? "wall" : "wall_shelves");
        Put(Dungeon(piece).c_str(), {float(i) * T, 0.0f, back});
    }
    for (int side = -1; side <= 1; side += 2)
        for (int j = -2; j <= -1; ++j) Put(Dungeon("wall").c_str(), {float(side) * (1.5f * T + 0.5f * kScale), 0.0f, (float(j) + 0.5f) * T}, glm::half_pi<float>());
}

void Interior::Lamp(glm::vec3 pos, glm::vec3 color, float strength, bool flame) {
    Entity e = m_world.CreateEntity("Lamp");
    e.Local().position = pos;
    LightComponent light{LightComponent::Type::Point, color, strength};
    light.range = 11.0f;
    light.flicker = flame ? 0.45f : 0.1f;
    e.Add<LightComponent>(light);
    if (flame) {
        auto fire = ParticlePreset("Fire");
        fire.rate = 34.0f;
        fire.sizeStart = 0.2f;
        e.Add<ParticleEmitterComponent>(fire);
    }
}

Interior::Interior(Place place, CharacterClass cls, Look look, const MaskArt& mask, Worn worn) : m_place(place) {
    const bool inn = place == Place::Inn, shop = place == Place::Shop;
    Environment& env = m_world.environment;
    env.skyZenith = inn ? glm::vec3(0.10f, 0.07f, 0.06f) : glm::vec3(0.07f, 0.06f, 0.07f);
    env.skyHorizon = inn ? glm::vec3(0.16f, 0.11f, 0.08f) : glm::vec3(0.12f, 0.08f, 0.07f);
    env.groundColor = {0.10f, 0.07f, 0.05f};
    env.ambientIntensity = 0.75f;
    env.fogDensity = 0.0f;
    env.exposure = 0.95f;
    env.shadowDistance = 30.0f;
    env.shadows = g_shadows;
    Entity sun = m_world.CreateEntity("Fill"); // soft light from the open front, so nothing is in silhouette
    sun.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(0.35f, -0.75f, -0.6f)), glm::vec3(0, 1, 0));
    sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, inn ? glm::vec3(1.0f, 0.82f, 0.62f) : glm::vec3(0.95f, 0.8f, 0.7f), 1.7f});

    const float T = 4.0f * kScale, wallZ = -2.0f * T;
    Room(inn || shop ? "floor_wood_large" : "floor_tile_large");
    if (shop) {
        // shelves of wares along the back, chests and crates of stock, the counter with the shopkeeper behind it
        Put(Dungeon("shelf_large").c_str(), {-3.2f, 0.0f, wallZ + 0.6f}, 0.0f, 0.8f);
        Put(Dungeon("shelf_large").c_str(), {-0.9f, 0.0f, wallZ + 0.6f}, 0.0f, 0.8f);
        Put("assets/dungeon/chest_gold.glb", {-4.0f, 0.0f, -1.2f}, 0.6f, 0.8f);
        Put(Dungeon("chest").c_str(), {-3.0f, 0.0f, -0.2f}, 0.2f, 0.7f);
        Put(Dungeon("crates_stacked").c_str(), {4.2f, 0.0f, -0.6f}, -0.4f, 0.7f);
        Put(Dungeon("table_long_decorated_A").c_str(), {2.3f, 0.0f, -2.5f}, 0.0f, 0.65f); // the counter
        Put(Dungeon("candle_triple").c_str(), {3.4f, 0.92f, -2.4f}, 0.0f, 0.8f);
        Put(Dungeon("sword_shield_gold").c_str(), {2.6f, 2.1f, wallZ + 0.42f});
        Put(Dungeon("banner_patternA_red").c_str(), {1.2f, 0.0f, wallZ + 0.4f}, 0.0f, 0.8f);
        Lamp({3.4f, 1.6f, -2.4f}, {1.0f, 0.78f, 0.45f}, 5.0f, true);
        Lamp({-2.0f, 2.8f, -1.2f}, {1.0f, 0.72f, 0.48f}, 4.5f, false);
    } else if (inn) {
        // beds along the left wall, the long table in the middle, kegs and the counter on the right
        Put(Dungeon("bed_decorated").c_str(), {-3.6f, 0.0f, wallZ + 1.9f}, 0.0f);
        Put(Dungeon("bed_decorated").c_str(), {-1.5f, 0.0f, wallZ + 1.9f}, 0.0f);
        Put(Dungeon("table_long_decorated_A").c_str(), {0.4f, 0.0f, -1.6f}, glm::half_pi<float>(), 0.7f);
        Put(Dungeon("chair").c_str(), {-0.3f, 0.0f, -0.7f}, glm::pi<float>(), 0.75f);
        Put(Dungeon("chair").c_str(), {1.1f, 0.0f, -0.7f}, glm::pi<float>(), 0.75f);
        Put(Dungeon("keg_decorated").c_str(), {3.3f, 0.0f, wallZ + 1.3f}, 0.0f, 0.75f);
        Put(Dungeon("table_medium").c_str(), {3.2f, 0.0f, -2.2f}, 0.0f, 0.75f);
        Put(Dungeon("plate_food_A").c_str(), {3.2f, 0.76f, -2.2f}, 0.0f, 0.75f);
        Put(Dungeon("barrel_small_stack").c_str(), {4.1f, 0.0f, -0.2f}, -0.5f, 0.75f);
        Put(Dungeon("torch_mounted").c_str(), {-2.5f, 2.0f, wallZ + 0.05f});
        Lamp({-2.5f, 2.5f, wallZ + 0.5f}, {1.0f, 0.6f, 0.28f}, 7.0f, true);
        Lamp({2.6f, 2.6f, -1.2f}, {1.0f, 0.75f, 0.45f}, 5.0f, false);
    } else {
        // the forge at the back, racks and crates, the smith behind the bench
        Put("assets/hex/weaponrack.gltf", {-3.4f, 0.0f, wallZ + 0.9f}, 0.0f, 8.5f);
        Put(Dungeon("sword_shield_gold").c_str(), {0.0f, 2.1f, wallZ + 0.42f});
        Put(Dungeon("box_stacked").c_str(), {-4.0f, 0.0f, -1.0f}, 0.4f, 0.5f);
        Put(Dungeon("trunk_large_A").c_str(), {4.0f, 0.0f, -0.6f}, -glm::half_pi<float>(), 0.8f);
        Put(Dungeon("table_medium").c_str(), {2.2f, 0.0f, -2.4f}, 0.0f, 0.8f);
        Put(Dungeon("barrel_large").c_str(), {-1.6f, 0.0f, wallZ + 1.0f}, 0.0f, 0.7f);
        Put(Dungeon("torch_lit").c_str(), {0.9f, 0.0f, wallZ + 0.9f}, 0.0f, 1.3f); // the forge fire
        Lamp({0.9f, 1.9f, wallZ + 0.9f}, {1.0f, 0.5f, 0.18f}, 9.0f, true);
        Lamp({-2.6f, 2.6f, -1.0f}, {1.0f, 0.7f, 0.45f}, 4.0f, false);
    }
    // The keeper behind the counter, and us in front of it.
    m_keeper = m_world.CreateEntity("Keeper");
    m_keeper.Local().position = inn ? glm::vec3(3.2f, 0.0f, -3.4f) : shop ? glm::vec3(2.3f, 0.0f, -3.6f) : glm::vec3(2.2f, 0.0f, -3.7f);
    m_keeper.Local().rotation = Yaw(glm::pi<float>() + 0.5f); // facing out into the room
    Entity keeper = SpawnHero(m_world, inn ? CharacterClass::Barbarian : shop ? CharacterClass::Rogue : CharacterClass::Knight, m_keeper,
                              inn || shop ? look::kNoHat : Look(look::kNoHat | look::kNoCape));
    if (keeper && inn) { // the innkeeper carries a mug, not an axe
        for (const char* part : {"2H_Axe", "Mug"})
            if (Entity e = keeper.FindChild(part))
                if (auto* mr = e.TryGet<MeshRendererComponent>()) mr->visible = std::string_view(part) == "Mug";
    }
    m_hero = m_world.CreateEntity("Hero");
    m_hero.Local().position = inn ? glm::vec3(1.6f, 0.0f, -0.4f) : shop ? glm::vec3(1.2f, 0.0f, -0.7f) : glm::vec3(0.6f, 0.0f, -0.9f);
    m_hero.Local().rotation = Yaw(-0.55f); // towards the keeper
    Entity hero = SpawnHero(m_world, cls, m_hero, look, &mask, worn);
    (void)hero;

    m_camera = m_world.CreateEntity("RoomCamera");
    auto& cam = m_camera.Add<CameraComponent>();
    cam.fovDegrees = 34.0f;
    cam.farPlane = 120.0f;
    const glm::vec3 eye(1.4f, 6.6f, 10.2f), at(1.6f, 1.1f, -2.0f); // (off to the left: the menu sits on the right)
    m_camera.Local().position = eye;
    m_camera.Local().rotation = glm::quatLookAt(glm::normalize(at - eye), glm::vec3(0, 1, 0));
    m_world.RefreshTransforms();
}

void Interior::Cheer() {
    for (Entity c : m_hero.Children()) PlayOnce(c, "Cheer");
    m_cheer = 1.6f;
}

void Interior::Update(float dt) {
    m_clock += dt;
    if (m_cheer > 0.0f && (m_cheer -= dt) <= 0.0f)
        for (Entity c : m_hero.Children()) BackToLocomotion(c);
    m_world.Update(dt);
}

} // namespace realms::client
