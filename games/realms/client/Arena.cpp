#include "Arena.h"

#include "Ground.h"

#include <SDL.h>
#include <imgui.h>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <format>

using namespace ember;

namespace realms::client {

ArenaTheme ThemeFor(const Zone& zone, glm::vec2 centre) {
    const Region region = zone.RegionAt(centre);
    if (region == Region::Ruins || region == Region::Depths) return ArenaTheme::Ruins;
    if (region == Region::Town) return ArenaTheme::Town;
    if (region == Region::Farms) return ArenaTheme::Farm;
    int water = 0, trees = 0, hills = 0;
    const HexCoord h = zone.HexAt(centre);
    for (int dr = -2; dr <= 2; ++dr)
        for (int dc = -2; dc <= 2; ++dc) {
            const HexCoord n{h.c + dc, h.r + dr};
            if (!Zone::InGrid(n) || glm::distance(zone.HexCenter(n), centre) > 16.0f) continue;
            const Ground g = zone.GroundAt(n);
            water += g == Ground::River || g == Ground::Lake || g == Ground::Bridge;
            trees += g == Ground::Forest;
            hills += g == Ground::Hill || g == Ground::Mountain;
        }
    if (water >= 2) return ArenaTheme::Shore;
    if (trees >= 4) return ArenaTheme::Forest;
    if (hills >= 4) return ArenaTheme::Highland;
    switch (region) {
        case Region::Forest: return ArenaTheme::Forest;
        case Region::Ruins: return ArenaTheme::Ruins;
        case Region::River:
        case Region::Lake: return ArenaTheme::Shore;
        case Region::Mountains: return ArenaTheme::Highland;
        case Region::Town: return ArenaTheme::Town;
        case Region::Farms: return ArenaTheme::Farm;
        default: return ArenaTheme::Meadow;
    }
}

const char* ThemeName(ArenaTheme theme) {
    switch (theme) {
        case ArenaTheme::Forest: return "Forest";
        case ArenaTheme::Ruins: return "Ruins";
        case ArenaTheme::Shore: return "Shore";
        case ArenaTheme::Highland: return "Highland";
        case ArenaTheme::Town: return "Town";
        case ArenaTheme::Farm: return "Farm";
        default: return "Meadow";
    }
}

namespace {

// Everything that makes one theme look like itself.
struct Look {
    glm::vec3 zenith, horizon, sunColor, sunDir;
    float sun, ambient, fog, exposure;
    glm::vec3 topA, topB, side, seam, rock;
};

Look LookFor(ArenaTheme t);
// The tiles' colours by where the fight is: the Sunscar's sand, the Buried Tomb's sandstone.
Look LookFor(ArenaTheme t, Realm realm) {
    Look look = LookFor(t);
    if (realm == Realm::Sunscar) {
        look.topA = {0.72f, 0.55f, 0.33f}, look.topB = {0.66f, 0.5f, 0.3f}, look.side = {0.55f, 0.37f, 0.22f};
        look.seam = {0.6f, 0.43f, 0.22f}, look.rock = {0.66f, 0.44f, 0.3f};
    } else if (realm == Realm::Tomb) {
        look.topA = {0.6f, 0.47f, 0.3f}, look.topB = {0.55f, 0.43f, 0.27f}, look.side = {0.4f, 0.28f, 0.18f};
        look.seam = {0.55f, 0.4f, 0.2f}, look.rock = {0.5f, 0.38f, 0.26f};
    }
    return look;
}

Look LookFor(ArenaTheme t) {
    switch (t) {
        case ArenaTheme::Forest: // deep green shade, shafts of warm light
            return {{0.22f, 0.42f, 0.5f}, {0.55f, 0.66f, 0.5f}, {1.0f, 0.88f, 0.66f}, {-0.5f, -0.75f, -0.4f}, 2.4f, 0.5f, 0.006f, 0.9f,
                    {0.22f, 0.45f, 0.14f}, {0.18f, 0.39f, 0.12f}, {0.33f, 0.24f, 0.14f}, {0.35f, 0.42f, 0.1f}, {0.42f, 0.44f, 0.38f}};
        case ArenaTheme::Ruins: // dusk: violet sky, cool stone, torchlight
            return {{0.2f, 0.18f, 0.38f}, {0.78f, 0.52f, 0.46f}, {1.0f, 0.62f, 0.42f}, {-0.75f, -0.38f, -0.5f}, 2.1f, 0.45f, 0.005f, 0.95f,
                    {0.56f, 0.54f, 0.5f}, {0.49f, 0.47f, 0.44f}, {0.3f, 0.28f, 0.27f}, {0.5f, 0.3f, 0.12f}, {0.38f, 0.36f, 0.36f}};
        case ArenaTheme::Shore: // bright, sandy, sea-blue haze
            return {{0.26f, 0.52f, 0.85f}, {0.78f, 0.86f, 0.9f}, {1.0f, 0.93f, 0.8f}, {-0.45f, -0.7f, -0.55f}, 2.8f, 0.55f, 0.0035f, 0.85f,
                    {0.66f, 0.56f, 0.38f}, {0.6f, 0.5f, 0.34f}, {0.5f, 0.38f, 0.24f}, {0.6f, 0.45f, 0.2f}, {0.55f, 0.55f, 0.52f}};
        case ArenaTheme::Highland: // thin cold air, grey rock
            return {{0.32f, 0.48f, 0.72f}, {0.78f, 0.8f, 0.84f}, {1.0f, 0.95f, 0.88f}, {-0.6f, -0.6f, -0.5f}, 2.7f, 0.55f, 0.004f, 0.85f,
                    {0.46f, 0.5f, 0.36f}, {0.5f, 0.5f, 0.46f}, {0.36f, 0.33f, 0.3f}, {0.4f, 0.38f, 0.3f}, {0.5f, 0.49f, 0.47f}};
        case ArenaTheme::Town: // cobbles and warm evening light
            return {{0.3f, 0.5f, 0.82f}, {0.9f, 0.78f, 0.62f}, {1.0f, 0.82f, 0.6f}, {-0.62f, -0.5f, -0.6f}, 2.8f, 0.5f, 0.0035f, 0.88f,
                    {0.5f, 0.45f, 0.38f}, {0.44f, 0.4f, 0.34f}, {0.4f, 0.3f, 0.2f}, {0.6f, 0.4f, 0.15f}, {0.48f, 0.46f, 0.44f}};
        case ArenaTheme::Farm: // golden afternoon over the fields
            return {{0.3f, 0.52f, 0.85f}, {0.95f, 0.85f, 0.62f}, {1.0f, 0.86f, 0.62f}, {-0.6f, -0.5f, -0.55f}, 3.0f, 0.5f, 0.0035f, 0.85f,
                    {0.52f, 0.6f, 0.2f}, {0.6f, 0.58f, 0.22f}, {0.48f, 0.32f, 0.16f}, {0.6f, 0.48f, 0.12f}, {0.5f, 0.48f, 0.42f}};
        default: // meadow
            return {{0.3f, 0.52f, 0.85f}, {0.82f, 0.82f, 0.72f}, {1.0f, 0.88f, 0.7f}, {-0.6f, -0.55f, -0.55f}, 2.9f, 0.5f, 0.0035f, 0.85f,
                    {0.3f, 0.56f, 0.14f}, {0.24f, 0.47f, 0.11f}, {0.48f, 0.3f, 0.15f}, {0.45f, 0.35f, 0.1f}, {0.5f, 0.5f, 0.52f}};
    }
}

struct Rng {
    std::uint32_t s;
    float Float() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s >> 8) / 16777216.0f; }
    int Int(int n) { return int(Float() * float(n)) % n; }
    template <std::size_t N> const char* Pick(const char* const (&list)[N]) { return list[Int(int(N))]; }
};

MaterialRef Flat(const char* name, glm::vec3 color, float roughness = 0.9f) {
    MaterialRef m = Material::CreateLit(name);
    m->Set("u_BaseColor", glm::vec4(color, 1.0f));
    m->Set("u_Roughness", roughness);
    return m;
}


constexpr float kRipple = 0.045f; // seconds per metre from the middle as the tiles rise
} // namespace

BattleArena::BattleArena(const Zone& zone, const BattleField& field, std::uint32_t seed)
    : m_field(field), m_theme(ThemeFor(zone, field.centre)), m_realm(zone.Which()) {
    Look look = LookFor(m_theme, zone.Which());
    if (zone.Which() == Realm::Sunscar) { // the desert: a hard white sun, a pale hazy sky (its sand: LookFor)
        look.zenith = {0.32f, 0.55f, 0.88f}, look.horizon = {0.96f, 0.86f, 0.68f};
        look.sunColor = {1.0f, 0.92f, 0.76f}, look.fog *= 1.3f, look.exposure = 0.68f;
    } else if (zone.Which() == Realm::Tomb) { // the Buried Tomb: sandstone in torchlight
        look.zenith = {0.05f, 0.04f, 0.03f}, look.horizon = {0.2f, 0.14f, 0.08f};
        look.sunColor = {1.0f, 0.72f, 0.45f}, look.sun *= 0.45f, look.fog *= 2.5f, look.exposure = 0.95f;
    }
    if (g_night > 0.05f && IsSurface(zone.Which())) { // a battle at night: under the moon
        const float n = g_night;
        look.zenith = glm::mix(look.zenith, glm::vec3(0.012f, 0.02f, 0.06f), n);
        look.horizon = glm::mix(look.horizon, glm::vec3(0.04f, 0.055f, 0.11f), n);
        look.sunColor = glm::mix(look.sunColor, glm::vec3(0.5f, 0.6f, 1.0f), n);
        look.sun *= glm::mix(1.0f, 0.3f, n);
        look.exposure *= glm::mix(1.0f, 1.3f, n);
    }
    if (zone.Which() == Realm::Darkwood || zone.Which() == Realm::Rootdeep) { // the same places, under the Darkwood's gloom
        look.zenith = {0.05f, 0.07f, 0.09f}, look.horizon = {0.16f, 0.2f, 0.19f};
        look.sunColor = {0.62f, 0.74f, 0.9f}, look.sun *= 0.35f;
        look.fog *= 3.0f, look.exposure = 0.95f;
        for (glm::vec3* c : {&look.topA, &look.topB, &look.side, &look.seam, &look.rock}) *c *= glm::vec3(0.62f, 0.7f, 0.62f);
    }
    Environment& env = m_world.environment;
    env.shadows = g_shadows;
    env.skyZenith = look.zenith;
    env.skyHorizon = look.horizon;
    env.groundColor = look.side * 0.6f;
    env.ambientIntensity = look.ambient;
    env.fogDensity = look.fog;
    env.exposure = look.exposure;
    env.shadowDistance = 55.0f;
    Entity sun = m_world.CreateEntity("Sun");
    sun.Local().rotation = glm::quatLookAt(glm::normalize(look.sunDir), glm::vec3(0, 1, 0));
    sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, look.sunColor, look.sun});

    BuildBackdrop(zone, seed);
    BuildTiles(zone, seed);

    m_camera = m_world.CreateEntity("ArenaCamera");
    auto& cam = m_camera.Add<CameraComponent>();
    cam.fovDegrees = 30.0f;
    cam.farPlane = 400.0f;

    m_music = m_world.CreateEntity("BattleMusic");
    auto& music = m_music.Add<AudioSourceComponent>("assets/audio/battle_loop.wav", 0.0f, true);
    music.spatial = false;
    m_world.RefreshTransforms();
}

Entity BattleArena::Prop(const char* asset, glm::vec3 pos, float yaw, float scale) {
    if (std::string_view(asset).find("/palm_") != std::string_view::npos && scale > 2.0f) scale *= 0.28f; // (palms are built in metres, not hex units)
    auto model = Assets::LoadModel(asset);
    if (!model) return {};
    Entity e = m_world.Instantiate(*model);
    e.Local().position = pos;
    e.Local().rotation = Yaw(yaw);
    e.Local().scale = glm::vec3(scale);
    return e;
}

// The land around the arena: the zone's hex tiles and props, picked for the theme and fading into fog.
void BattleArena::BuildBackdrop(const Zone& zone, std::uint32_t seed) {
    Rng rng{seed * 747796405u + 2891336453u};
    // Water lies where the real world has it (the arena is laid out round the bubble's centre).
    auto worldWater = [&](glm::vec2 local) {
        const Ground g = zone.GroundAt(zone.HexAt(m_field.centre + local));
        return g == Ground::River || g == Ground::Lake;
    };
    const float S = Zone::kHexScale;
    const bool sand = m_realm == Realm::Sunscar;
    auto hex = [sand](const char* n) { // (the Sunscar: dunes for hills, red cliffs, palms for trees, sandstone, red roofs)
        const std::string_view v(n);
        if (sand) {
            if (v.starts_with("hills_")) return std::string("assets/desert/dune_") + v[6] + ".gltf";
            if (v.starts_with("mountain_")) return std::string("assets/desert/cliff_") + v[9] + ".gltf";
            if (v.starts_with("tree")) return std::string("assets/desert/palm_") + (v.size() % 2 ? 'A' : 'B') + ".glb";
            if (v.starts_with("rock_single_")) return std::string("assets/desert/sandrock_") + v[12] + ".gltf";
            if (v.starts_with("building_") && v.ends_with("_yellow")) return std::string("assets/hex/") + std::string(v.substr(0, v.size() - 6)) + "red.gltf";
        }
        return std::string("assets/hex/") + n + ".gltf";
    };
    auto dungeon = [](const char* n) { return std::string("assets/dungeon/") + n + ".gltf.glb"; };
    static const char* bigTrees[] = {"trees_A_large", "trees_B_large", "trees_A_medium", "trees_B_medium"};
    static const char* oneTree[] = {"tree_single_A", "tree_single_B"};
    static const char* rocks[] = {"rock_single_A", "rock_single_C", "rock_single_E"};
    static const char* hills[] = {"hills_A_trees", "hills_B_trees", "hills_C_trees", "hills_C"};
    static const char* mountains[] = {"mountain_A_grass_trees", "mountain_B_grass", "mountain_C_grass_trees", "mountain_A_grass"};
    static const char* houses[] = {"building_home_A_yellow", "building_home_B_yellow", "building_tavern_yellow",
                                   "building_market_yellow", "building_blacksmith_yellow"};
    static const char* clutter[] = {"barrel", "crate_A_big", "sack", "crate_B_small"};
    static const char* walls[] = {"wall_broken", "wall_arched", "wall_half"};
    static const char* rubble[] = {"rubble_large", "rubble_half", "pillar", "column"};

    std::vector<HexPatch> land;
    for (int r = -8; r <= 8; ++r)
        for (int c = -9; c <= 9; ++c) {
            const glm::vec2 p(float(c) * Zone::kHexWidth + ((r & 1) ? Zone::kHexWidth * 0.5f : 0.0f), float(r) * Zone::kHexRow);
            const float d = glm::length(p);
            if (d > 62.0f) continue;
            const glm::vec3 at(p.x, 0.0f, p.y);
            const float turn = float(rng.Int(6)) * 1.0471976f;
            const bool water = worldWater(p);
            const bool ring = std::max(std::abs(p.x), std::abs(p.y)) > 16.5f; // clear of the battleground, so scenery never lands on a fighter
            if (water) {
                Prop(hex("hex_water").c_str(), at, 0.0f, S);
                if (rng.Float() < 0.35f) Prop(hex(rng.Float() < 0.5f ? "waterlily_A" : "waterlily_B").c_str(), at + glm::vec3(rng.Float() * 4 - 2, 0, rng.Float() * 4 - 2), turn, S);
                continue;
            }
            // Far tiles: hills or mountains close the view.
            if (d > 34.0f && (m_theme == ArenaTheme::Highland || (rng.Float() < 0.45f && m_theme != ArenaTheme::Shore))) {
                Prop(hex(m_theme == ArenaTheme::Highland ? rng.Pick(mountains) : rng.Pick(hills)).c_str(), at, turn, S);
                land.push_back({p, true, 0, 0});
                continue;
            }
            land.push_back({p, true, 0, 0}); // (one seamless mesh, not a tile each)
            if (!ring) continue;
            const glm::vec2 toCentre = -p / std::max(d, 0.01f);
            const float facing = std::atan2(toCentre.x, toCentre.y);
            const float roll = rng.Float();
            switch (m_theme) {
                case ArenaTheme::Forest:
                    if (roll < 0.85f) Prop(hex(rng.Pick(bigTrees)).c_str(), at, turn, S);
                    break;
                case ArenaTheme::Ruins:
                    if (d < 26.0f && roll < 0.7f) {
                        Prop(dungeon(rng.Pick(walls)).c_str(), at, facing + 1.5707963f, 1.5f);
                        if (rng.Float() < 0.5f) {
                            Entity torch = Prop(dungeon("torch_lit").c_str(), at + glm::vec3(toCentre.x, 0, toCentre.y) * 3.0f, 0.0f, 1.4f);
                            Entity flame = m_world.CreateEntity("Flame");
                            flame.Local().position = at + glm::vec3(toCentre.x * 3.0f, 1.6f, toCentre.y * 3.0f);
                            auto fire = ParticlePreset("Fire");
                            fire.rate = 30.0f;
                            fire.sizeStart = 0.16f;
                            flame.Add<ParticleEmitterComponent>(fire);
                            LightComponent light{LightComponent::Type::Point, {1.0f, 0.55f, 0.22f}, 6.0f};
                            light.range = 10.0f;
                            light.flicker = 0.5f;
                            flame.Add<LightComponent>(light);
                            (void)torch;
                        }
                    } else if (roll < 0.9f) {
                        Prop(dungeon(rng.Pick(rubble)).c_str(), at + glm::vec3(rng.Float() * 4 - 2, 0, rng.Float() * 4 - 2), turn, 1.2f);
                    }
                    break;
                case ArenaTheme::Town:
                    if (d < 30.0f && roll < 0.7f) Prop(hex(rng.Pick(houses)).c_str(), at, facing, S);
                    else if (roll < 0.9f) Prop(hex(rng.Pick(clutter)).c_str(), at + glm::vec3(rng.Float() * 4 - 2, 0, rng.Float() * 4 - 2), turn, S);
                    break;
                case ArenaTheme::Farm:
                    if (roll < 0.6f) Prop(hex("building_grain").c_str(), at, float(rng.Int(3)) * 1.0471976f, S);
                    else if (roll < 0.68f) Prop(hex("building_windmill_yellow").c_str(), at, facing, S);
                    else if (roll < 0.85f) Prop(hex("fence_wood_straight").c_str(), at, float(rng.Int(6)) * 1.0471976f, S);
                    break;
                case ArenaTheme::Highland:
                    if (roll < 0.5f) Prop(hex(rng.Pick(rocks)).c_str(), at + glm::vec3(rng.Float() * 4 - 2, 0, rng.Float() * 4 - 2), turn, S * 1.4f);
                    else if (roll < 0.75f) Prop(hex(rng.Pick(hills)).c_str(), at, turn, S);
                    break;
                case ArenaTheme::Shore:
                    if (roll < 0.35f)
                        Prop(hex(rng.Float() < 0.5f ? "waterplant_A" : "waterplant_B").c_str(), at, turn, S);
                    else if (roll < 0.2f) Prop(hex(rng.Pick(rocks)).c_str(), at, turn, S);
                    break;
                default: // meadow
                    if (roll < 0.3f) Prop(hex(rng.Pick(oneTree)).c_str(), at + glm::vec3(rng.Float() * 4 - 2, 0, rng.Float() * 4 - 2), turn, S);
                    else if (roll < 0.45f) Prop(hex(rng.Pick(bigTrees)).c_str(), at, turn, S);
                    else if (roll < 0.6f) Prop(hex(rng.Pick(rocks)).c_str(), at, turn, S);
                    break;
            }
        }

    AddSeamlessGround(m_world, land, m_realm == Realm::Sunscar ? "assets/desert/sand_hex.gltf" : "assets/hex/hex_grass.gltf");

    // Life in the air.
    Entity air = m_world.CreateEntity("Air");
    air.Local().position = {0.0f, 2.0f, 0.0f};
    auto motes = ParticlePreset(m_theme == ArenaTheme::Ruins ? "Fire" : "Magic");
    motes.rate = 6.0f;
    motes.maxParticles = 80;
    motes.spawnRadius = 16.0f;
    motes.velocity = {0.2f, 0.25f, 0.1f};
    motes.gravity = {0.0f, 0.05f, 0.0f};
    motes.lifetimeMin = 4.0f;
    motes.lifetimeMax = 7.0f;
    motes.sizeStart = motes.sizeEnd = 0.05f;
    motes.intensity = 3.0f;
    switch (m_theme) {
        case ArenaTheme::Forest:
            motes.colorStart = {0.75f, 1.0f, 0.3f, 1.0f}; // fireflies
            motes.colorEnd = {0.9f, 1.0f, 0.4f, 0.0f};
            break;
        case ArenaTheme::Ruins:
            motes.colorStart = {1.0f, 0.55f, 0.2f, 1.0f}; // embers
            motes.colorEnd = {0.8f, 0.2f, 0.05f, 0.0f};
            motes.velocity = {0.1f, 0.6f, 0.0f};
            break;
        default:
            motes.colorStart = {1.0f, 0.95f, 0.8f, 0.7f}; // pollen in the light
            motes.colorEnd = {1.0f, 0.9f, 0.7f, 0.0f};
            motes.intensity = 1.5f;
            break;
    }
    air.Add<ParticleEmitterComponent>(motes);
}

// The battleground: one column per tile (earth sides, a cap in the theme's colours over a thin
// seam that draws the grid), rock pillars, and whatever stood on the missing tiles.
void BattleArena::BuildTiles(const Zone& zone, std::uint32_t seed) {
    (void)zone;
    const Look look = LookFor(m_theme, m_realm);
    const MaterialRef topA = Flat("ArenaTopA", look.topA), topB = Flat("ArenaTopB", look.topB), side = Flat("ArenaSide", look.side);
    const MaterialRef rock = Flat("ArenaRock", look.rock, 0.8f), seam = Flat("ArenaSeam", look.side * 0.5f);
    seam->Set("u_Emissive", look.seam);
    if (!m_cube) m_cube = std::shared_ptr<Mesh>(Mesh::Cube(1.0f).release());
    const auto cube = m_cube;
    { // marks are a glowing frame round the tile (a filled square read as a puddle)
        std::vector<Vertex> v;
        std::vector<std::uint32_t> idx;
        const float o = 0.5f, in = 0.34f;
        const glm::vec2 outer[4] = {{-o, -o}, {o, -o}, {o, o}, {-o, o}}, inner[4] = {{-in, -in}, {in, -in}, {in, in}, {-in, in}};
        for (int k = 0; k < 4; ++k) {
            v.push_back({{outer[k].x, 0.0f, outer[k].y}, {0, 1, 0}, {0, 0}, {1, 0, 0, 1}});
            v.push_back({{inner[k].x, 0.0f, inner[k].y}, {0, 1, 0}, {0, 0}, {1, 0, 0, 1}});
        }
        for (std::uint32_t k = 0; k < 4; ++k) {
            const std::uint32_t a = k * 2, b = ((k + 1) % 4) * 2;
            idx.insert(idx.end(), {a, a + 1, b, b, a + 1, b + 1, a, b, a + 1, b, b + 1, a + 1}); // both sides
        }
        m_frame = std::make_shared<Mesh>(std::move(v), idx);
    }
    const glm::vec3 markColor[5] = {{0.35f, 0.85f, 1.0f}, {1.0f, 0.15f, 0.1f}, {1.0f, 1.0f, 1.0f}, {1.0f, 0.7f, 0.1f}, {0.25f, 1.0f, 0.4f}};
    for (int k = 0; k < 5; ++k) {
        m_markMat[k] = Flat("ArenaMark", markColor[k] * 0.5f);
        m_markMat[k]->Set("u_Emissive", markColor[k] * 1.3f);
    }
    m_markOf.fill(-1);
    Rng rng{seed * 2654435761u + 7u};
    auto part = [&](Entity parent, const MaterialRef& mat, glm::vec3 pos, glm::vec3 scale) {
        Entity e = m_world.CreateEntity("Part", parent);
        e.Local().position = pos;
        e.Local().scale = scale;
        e.Add<MeshRendererComponent>(MeshRendererComponent{cube, mat, true});
    };
    constexpr int N = BattleField::kSize;
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const glm::vec2 local = m_field.TileCentre(i, j) - m_field.centre;
            const std::uint8_t kind = m_field.tile[std::size_t(BattleField::Index(i, j))];
            if (kind == BattleField::None) continue; // off the field, or water
            if (kind == BattleField::Obstacle) {
                // Something stood here in the world (a tree, a wall, a house): the theme's obstacle. It can't be
                // walked through, and it stops arrows and spells.
                {
                    const float turn = rng.Float() * 6.28f;
                    const glm::vec3 at(local.x, 0.0f, local.y);
                    const float S = Zone::kHexScale;
                    // (sized to stand on its own tile, so it never swallows a fighter next to it)
                    const auto fit = [&](const char* asset, float footprint) {
                        auto model = Assets::LoadModel(asset);
                        if (!model) return;
                        const float wide = std::max(model->boundsMax.x - model->boundsMin.x, model->boundsMax.z - model->boundsMin.z);
                        Prop(asset, at, turn, footprint / std::max(0.05f, wide));
                    };
                    (void)S;
                    switch (m_theme) {
                        case ArenaTheme::Ruins: fit(rng.Float() < 0.5f ? "assets/dungeon/pillar.gltf.glb" : "assets/dungeon/column.gltf.glb", 0.8f); break;
                        case ArenaTheme::Town: fit(rng.Float() < 0.5f ? "assets/hex/barrel.gltf" : "assets/hex/crate_A_big.gltf", 0.8f); break;
                        case ArenaTheme::Farm: fit(rng.Float() < 0.5f ? "assets/hex/sack.gltf" : "assets/hex/crate_B_small.gltf", 0.75f); break;
                        case ArenaTheme::Shore:
                        case ArenaTheme::Highland: fit(m_realm == Realm::Sunscar ? "assets/desert/sandrock_A.gltf" : "assets/hex/rock_single_A.gltf", 0.9f); break;
                        default:
                            if (m_realm == Realm::Sunscar) { // (a palm's trunk would be lost on one tile: sandstone)
                                fit(rng.Float() < 0.5f ? "assets/desert/sandrock_A.gltf" : "assets/desert/sandrock_E.gltf", 0.9f);
                                break;
                            }
                            fit(rng.Float() < 0.5f ? "assets/hex/tree_single_A.gltf" : "assets/hex/tree_single_B.gltf", 0.95f + rng.Float() * 0.25f); break;
                    }
                }
                continue;
            }
            TileView t;
            t.top = m_field.Top(i, j) + (kind == BattleField::Rock ? 1.2f : 0.0f);
            t.delay = glm::length(local) * kRipple;
            t.e = m_world.CreateEntity("Tile");
            t.e.Local().position = {local.x, -(t.top + 0.6f), local.y}; // starts underground
            const float depth = t.top + 0.4f;
            if (kind == BattleField::Rock) {
                part(t.e, rock, {0.0f, t.top - depth * 0.5f, 0.0f}, {0.9f, depth, 0.9f});
                part(t.e, rock, {0.08f, t.top + 0.1f, -0.05f}, {0.6f, 0.3f, 0.6f});
            } else {
                part(t.e, side, {0.0f, t.top - 0.1f - depth * 0.5f, 0.0f}, {0.98f, depth, 0.98f});
                part(t.e, seam, {0.0f, t.top - 0.06f, 0.0f}, {1.0f, 0.1f, 1.0f});
                part(t.e, ((i + j) & 1) ? topA : topB, {0.0f, t.top - 0.05f, 0.0f}, {0.9f, 0.1f, 0.9f});
                Entity mark = m_world.CreateEntity("Mark", t.e); // lit when the tile is in reach, a target...
                mark.Local().position = {0.0f, t.top + 0.012f, 0.0f};
                mark.Local().scale = glm::vec3(0.92f);
                mark.Add<MeshRendererComponent>(MeshRendererComponent{m_frame, m_markMat[0], false}).visible = false;
                m_overlay[std::size_t(BattleField::Index(i, j))] = mark;
            }
            m_tiles.push_back(t);
        }
    // dust thrown up as the ground rises
    Entity dust = m_world.CreateEntity("RiseDust");
    dust.Local().position = {0.0f, 0.2f, 0.0f};
    auto d = ParticlePreset("Dust");
    d.spawnRadius = kBubbleRadius * 0.8f;
    d.maxParticles = 300;
    d.sizeStart = 0.2f;
    d.sizeEnd = 0.7f;
    d.lifetimeMax = 1.6f;
    d.burstOnStart = 260;
    dust.Add<ParticleEmitterComponent>(d);
}

float BattleArena::Rise(float delay) const {
    const float t = std::clamp((m_age - 0.25f - delay) / 0.35f, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

glm::vec3 BattleArena::TilePos(int tile) const {
    const int i = tile % BattleField::kSize, j = tile / BattleField::kSize;
    const glm::vec2 local = m_field.TileCentre(i, j) - m_field.centre;
    return {local.x, m_field.Top(i, j) * Rise(glm::length(local) * kRipple), local.y};
}

// --------------------------------------------------------------------------------------
// Fighters
// --------------------------------------------------------------------------------------
namespace {
const char* AttackClip(const UnitKey& key, std::uint8_t kind) {
    if (key.side == kHeroes) {
        static const char* clips[] = {"1H_Melee_Attack_Slice_Diagonal", "2H_Melee_Attack_Chop", "Spellcast_Shoot", "1H_Melee_Attack_Stab",
                                      "2H_Ranged_Shoot"};
        return clips[std::min<int>(kind, 4)];
    }
    static const char* clips[] = {"1H_Melee_Attack_Chop", "1H_Melee_Attack_Slice_Horizontal", "Dualwield_Melee_Attack_Slice", "Spellcast_Shoot", "Bite", "Bite",
                                  "Bite", "Unarmed_Melee_Attack_Punch_A"}; // (... the scorpion's sting, the mummy's grasp)
    return clips[std::min<int>(kind, int(MonsterKind::Count) - 1)];
}
bool Ranged(const UnitKey& key, std::uint8_t kind) {
    if (key.side == kMonsters && MonsterKindOf(kind) == MonsterKind::Scorpion) return false; // (its sting reaches two tiles: no bolt)
    return (key.side == kHeroes ? HeroStats(CharacterClass(std::min<int>(kind, int(CharacterClass::Count) - 1))) : MonsterStats(MonsterKindOf(kind))).range > 1;
}
} // namespace

BattleArena::Unit* BattleArena::Find(UnitKey key) {
    for (Unit& u : m_units)
        if (u.key == key) return &u;
    return nullptr;
}

void BattleArena::Play(Unit& u, const char* clip, float seconds) {
    client::PlayOnce(u.model, clip, 0.12f);
    u.oneShot = seconds;
}

void BattleArena::Sync(const std::vector<BattleUnit>& units, const std::function<std::string(std::uint16_t)>& heroName) {
    for (auto it = m_units.begin(); it != m_units.end();) { // fighters who left
        if (rules::Find(units, it->key.side, it->key.id) < 0) {
            if (it->root.Valid()) m_world.DestroyEntity(it->root);
            it = m_units.erase(it);
        } else {
            ++it;
        }
    }
    for (const BattleUnit& src : units) {
        Unit* u = Find({src.side, src.id});
        if (!u) {
            Unit made;
            made.key = {src.side, src.id};
            made.kind = src.kind;
            made.root = m_world.CreateEntity(src.side == kHeroes ? "Hero" : "Skeleton");
            made.model = src.side == kHeroes ? SpawnHero(m_world, CharacterClass(src.kind), made.root, heroLook ? heroLook(src.id) : realms::Look(0), heroMask ? heroMask(src.id) : nullptr, heroWorn ? heroWorn(src.id) : Worn{})
                                             : SpawnSkeleton(m_world, MonsterKind(src.kind), made.root, src.rank);
            made.label = src.side == kMonsters && src.rank == 3 ? std::format("{}  Lv {}", WorldBossName(m_realm), src.level)
                       : src.side == kMonsters && src.rank == 2 ? std::format("{}  Lv {}", BossName(m_realm), src.level) : std::format("{}{}  Lv {}", src.side == kMonsters && src.rank ? "Elite " : "", src.side == kHeroes ? heroName(src.id) : std::string(MonsterName(MonsterKind(src.kind))), src.level);
            made.tile = src.Tile();
            made.bow = src.side == kHeroes && heroWorn && TwoHanded(heroWorn(src.id).main);
            made.yaw = made.shownYaw = FacingYaw(src.facing);
            made.hp = src.hp;
            made.maxHp = src.maxHp;
            made.shownHp = float(src.hp) / float(std::max<int>(1, src.maxHp));
            made.alive = src.alive;
            if (!src.alive) {
                client::PlayOnce(made.model, src.side == kHeroes ? "Death_A" : "Death_C_Skeletons", 0.0f);
                made.oneShot = 1e9f;
            }
            made.root.Local().position = TilePos(made.tile);
            made.root.Local().rotation = Yaw(made.yaw);
            m_units.push_back(made);
        } else if (!Busy()) { // nothing playing: make sure we agree with the server
            u->tile = src.Tile();
            u->hp = src.hp;
            u->yaw = FacingYaw(src.facing);
        }
    }
}

void BattleArena::OnMoved(UnitKey unit, const std::vector<std::uint8_t>& path, int facing) {
    Unit* u = Find(unit);
    if (!u) return;
    for (std::size_t k = 0; k + 1 < path.size(); k += 2) u->path.push_back(BattleField::Index(path[k], path[k + 1]));
    u->walk = 0.0f;
    u->yaw = FacingYaw(facing);
    if (u->oneShot > 0.0f && u->alive) {
        u->oneShot = 0.0f;
        BackToLocomotion(u->model, 0.1f);
    }
}

void BattleArena::OnHit(UnitKey attacker, UnitKey target, int damage, int hpLeft, std::uint8_t flags, int facing, int natural, int total) {
    Unit* a = Find(attacker);
    Unit* t = Find(target);
    const bool bow = a && a->bow;
    const bool ranged = a && (bow || Ranged(a->key, a->kind));
    if (a) {
        a->yaw = FacingYaw(facing);
        if (t && (flags & kHitOpportunity)) { // a swing at someone walking off: shout it
            m_floaters.push_back({a->root.Local().position + glm::vec3(0.0f, 2.5f, 0.0f), "Opportunity attack!", {1.0f, 0.55f, 0.35f}, 0.0f, true});
        }
        if (t) { // look straight at the target
            const glm::vec3 d = TilePos(t->tile) - TilePos(a->tile);
            if (glm::length(glm::vec2(d.x, d.z)) > 0.01f) a->yaw = std::atan2(-d.x, -d.z);
        }
        if (bow) {
            Play(*a, "Bow_Shoot", kBowShotSeconds);
            Audio::Play("assets/audio/swing.wav", 0.45f); // (the string's twang comes with the arrow)
        } else {
            Play(*a, AttackClip(a->key, a->kind), 1.0f);
            Audio::Play(ranged ? "assets/audio/spell.wav" : "assets/audio/swing.wav", 0.6f);
        }
        if (ranged && t) { // a bolt flies across
            Bolt bolt;
            bolt.from = TilePos(a->tile) + glm::vec3(0.0f, 1.4f, 0.0f);
            bolt.to = TilePos(t->tile) + glm::vec3(0.0f, 1.0f, 0.0f);
            bolt.delay = bow ? kBowRelease : 0.3f;
            if (bow) { // (off the bow hand, a step towards the target)
                const glm::vec3 d = bolt.to - bolt.from;
                bolt.from += glm::normalize(glm::vec3(d.x, 0.0f, d.z) + glm::vec3(1e-4f)) * 0.7f;
            }
            bolt.e = m_world.CreateEntity("Bolt");
            bolt.e.Local().position = bolt.from;
            auto f = ParticlePreset("Magic");
            f.rate = 120.0f;
            f.maxParticles = 80;
            f.spawnRadius = 0.08f;
            f.lifetimeMin = 0.2f;
            f.lifetimeMax = 0.4f;
            f.sizeStart = 0.16f;
            f.velocity = {0.0f, 0.0f, 0.0f};
            if (bow) { // an arrow: a thin, quick streak
                f.rate = 260.0f;
                f.maxParticles = 120;
                f.spawnRadius = 0.02f;
                f.sizeStart = 0.07f;
                f.lifetimeMin = 0.08f;
                f.lifetimeMax = 0.16f;
            }
            f.colorStart = a->key.side == kMonsters ? glm::vec4(0.6f, 1.0f, 0.4f, 1.0f)
                           : bow || a->kind == std::uint8_t(CharacterClass::Archer) ? glm::vec4(1.0f, 0.9f, 0.7f, 1.0f) // an arrow, a crossbow bolt
                                                                             : glm::vec4(0.5f, 0.8f, 1.0f, 1.0f);
            f.colorEnd = {f.colorStart.r, f.colorStart.g, f.colorStart.b, 0.0f};
            f.intensity = 4.0f;
            f.emitting = false;
            bolt.e.Add<ParticleEmitterComponent>(f);
            LightComponent light{LightComponent::Type::Point, glm::vec3(f.colorStart), 0.0f};
            light.range = 6.0f;
            bolt.e.Add<LightComponent>(light);
            m_bolts.push_back(bolt);
        }
    }
    m_impacts.push_back({bow ? kBowRelease + 0.32f : ranged ? 0.62f : 0.45f, target, damage, hpLeft, flags, false, natural, total});
    m_acting = kAttackSeconds - 0.15f;
}

void BattleArena::OnHeal(UnitKey unit, int amount, int hp) {
    if (Unit* u = Find(unit); u && u->key.side == kHeroes) Play(*u, "Use_Item", 1.0f); // (a mummy draining life: no potion)
    m_impacts.push_back({0.5f, unit, amount, hp, 0, true});
    m_acting = kPotionSeconds - 0.15f;
}

void BattleArena::OnFace(UnitKey unit, int facing) {
    if (Unit* u = Find(unit)) u->yaw = FacingYaw(facing);
}

void BattleArena::Land(const Impact& impact) {
    Unit* u = Find(impact.target);
    if (!u) return;
    u->hp = impact.hp;
    const glm::vec3 at = u->root.Local().position + glm::vec3(0.0f, 2.0f, 0.0f);
    if (impact.heal) {
        m_floaters.push_back({at, std::format("+{}", impact.amount), {0.45f, 1.0f, 0.5f}, 0.0f, false});
        Audio::Play("assets/audio/heal.wav", 0.6f);
        Entity fx = m_world.CreateEntity("HealFx");
        fx.Local().position = u->root.Local().position + glm::vec3(0.0f, 0.3f, 0.0f);
        auto f = ParticlePreset("Magic");
        f.burstOnStart = 30;
        f.rate = 0.0f;
        f.spawnRadius = 0.5f;
        f.velocity = {0.0f, 1.6f, 0.0f};
        f.colorStart = {0.4f, 1.0f, 0.5f, 1.0f};
        f.colorEnd = {0.4f, 1.0f, 0.5f, 0.0f};
        fx.Add<ParticleEmitterComponent>(f);
        return;
    }
    const std::string roll = impact.natural ? std::format("  (d20: {}{})", impact.natural, impact.total != impact.natural ? std::format(" = {}", impact.total) : std::string()) : std::string();
    if (impact.flags & kHitMiss) { // the blow goes wide: a dodge, or a shield in the way
        m_floaters.push_back({at, impact.natural == 1 ? "Fumble!" + roll : "Miss" + roll, {0.7f, 0.75f, 0.85f}, 0.0f, false});
        const bool shield = u->key.side == kHeroes && u->kind == std::uint8_t(CharacterClass::Knight);
        Play(*u, shield ? "Block" : ((impact.natural & 1) ? "Dodge_Left" : "Dodge_Right"), 0.7f);
        Audio::Play("assets/audio/swing.wav", 0.35f);
        return;
    }
    std::string text = std::to_string(impact.amount);
    const bool flank = impact.flags & (kHitBack | kHitSide), crit = impact.flags & kHitCrit;
    if (crit) text = "CRITICAL " + text + "!";
    if (impact.flags & kHitBack) text += "  back!";
    else if (impact.flags & kHitSide) text += "  side";
    if (impact.flags & kHitHigh) text += "  high";
    text += roll;
    m_floaters.push_back({at, text, crit ? glm::vec3(1.0f, 0.35f, 0.25f) : flank ? glm::vec3(1.0f, 0.75f, 0.2f) : glm::vec3(1.0f, 1.0f, 1.0f), 0.0f,
                          bool(impact.flags & (kHitBack | kHitCrit))});
    Entity fx = m_world.CreateEntity("HitFx");
    fx.Local().position = u->root.Local().position + glm::vec3(0.0f, 1.1f, 0.0f);
    auto f = ParticlePreset("Sparks");
    f.burstOnStart = 18;
    f.rate = 0.0f;
    fx.Add<ParticleEmitterComponent>(f);
    if (impact.hp <= 0) {
        u->alive = false;
        client::PlayOnce(u->model, u->key.side == kHeroes ? "Death_A" : "Death_C_Skeletons", 0.1f);
        u->oneShot = 1e9f; // stays down
        Audio::Play(u->key.side == kHeroes ? "assets/audio/hit.wav" : "assets/audio/bones.wav", 0.8f);
    } else {
        Play(*u, "Hit_A", 0.55f);
        Audio::Play("assets/audio/hit.wav", 0.7f);
    }
}

void BattleArena::Cheer(std::uint8_t side) {
    for (Unit& u : m_units)
        if (u.alive && u.key.side == side) Play(u, "Cheer", 2.6f);
}

bool BattleArena::Busy() const {
    if (m_acting > 0.0f || !m_impacts.empty()) return true;
    for (const Unit& u : m_units)
        if (!u.path.empty()) return true;
    return false;
}

// --------------------------------------------------------------------------------------
// Marks and picking
// --------------------------------------------------------------------------------------
void BattleArena::ClearMarks() {
    for (int t : m_marked) {
        m_markOf[std::size_t(t)] = -1;
        if (Entity e = m_overlay[std::size_t(t)]; e.Valid()) e.Get<MeshRendererComponent>().visible = false;
    }
    m_marked.clear();
}

void BattleArena::MarkTile(int tile, Mark mark) {
    if (tile < 0 || tile >= int(m_overlay.size())) return;
    Entity e = m_overlay[std::size_t(tile)];
    if (!e.Valid()) return;
    if (m_markOf[std::size_t(tile)] < 0) m_marked.push_back(tile);
    m_markOf[std::size_t(tile)] = std::int8_t(mark);
    auto& mr = e.Get<MeshRendererComponent>();
    mr.visible = true;
    mr.material = m_markMat[int(mark)];
}

int BattleArena::PickTile(glm::vec2 mouse, glm::vec2 screenSize) {
    glm::mat4 view, proj;
    glm::vec3 eye;
    if (!m_world.CameraMatrices(screenSize.x / std::max(1.0f, screenSize.y), view, proj, eye)) return -1;
    const glm::vec2 ndc(mouse.x / screenSize.x * 2.0f - 1.0f, 1.0f - mouse.y / screenSize.y * 2.0f);
    const glm::mat4 inv = glm::inverse(proj * view);
    glm::vec4 a = inv * glm::vec4(ndc, -1.0f, 1.0f), b = inv * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec3 origin = glm::vec3(a) / a.w, dir = glm::normalize(glm::vec3(b) / b.w - origin);
    int best = -1;
    float bestT = 1e9f;
    // a fighter's body counts as its tile (easier to click than the ground under its feet)
    for (const Unit& u : m_units) {
        if (!u.alive) continue;
        const glm::vec3 lo = u.root.Local().position + glm::vec3(-0.4f, 0.0f, -0.4f), hi = lo + glm::vec3(0.8f, 1.8f, 0.8f);
        float t0 = 0.0f, t1 = 1e9f;
        for (int k = 0; k < 3; ++k) {
            const float inv = 1.0f / (std::abs(dir[k]) > 1e-6f ? dir[k] : 1e-6f);
            float n = (lo[k] - origin[k]) * inv, f = (hi[k] - origin[k]) * inv;
            if (n > f) std::swap(n, f);
            t0 = std::max(t0, n);
            t1 = std::min(t1, f);
        }
        if (t0 <= t1 && t0 < bestT) bestT = t0, best = u.tile;
    }
    if (std::abs(dir.y) > 1e-5f)
        for (int tile = 0; tile < BattleField::kSize * BattleField::kSize; ++tile) {
            if (!m_field.IsFloor(tile % BattleField::kSize, tile / BattleField::kSize)) continue;
            const glm::vec3 c = TilePos(tile);
            const float t = (c.y - origin.y) / dir.y;
            if (t <= 0.0f || t >= bestT) continue;
            const glm::vec3 p = origin + dir * t;
            if (std::abs(p.x - c.x) <= 0.5f && std::abs(p.z - c.z) <= 0.5f) bestT = t, best = tile;
        }
    return best;
}

glm::vec2 BattleArena::ScreenOf(int tile, glm::vec2 screenSize, float height) {
    glm::mat4 view, proj;
    glm::vec3 eye;
    if (!m_world.CameraMatrices(screenSize.x / std::max(1.0f, screenSize.y), view, proj, eye)) return {-1.0f, -1.0f};
    const glm::vec4 clip = proj * view * glm::vec4(TilePos(tile) + glm::vec3(0.0f, height, 0.0f), 1.0f);
    return {(clip.x / clip.w * 0.5f + 0.5f) * screenSize.x, (0.5f - clip.y / clip.w * 0.5f) * screenSize.y};
}

// --------------------------------------------------------------------------------------
void BattleArena::Update(float dt, bool input) {
    m_age += dt;
    m_acting = std::max(0.0f, m_acting - dt);
    for (const TileView& t : m_tiles)
        if (t.e.Valid()) t.e.Local().position.y = -(t.top + 0.6f) * (1.0f - Rise(t.delay));

    for (auto it = m_impacts.begin(); it != m_impacts.end();) {
        if ((it->delay -= dt) <= 0.0f) {
            const Impact impact = *it;
            it = m_impacts.erase(it);
            Land(impact);
        } else {
            ++it;
        }
    }
    for (auto it = m_bolts.begin(); it != m_bolts.end();) {
        if ((it->delay -= dt) > 0.0f) {
            ++it;
            continue;
        }
        it->t += dt / 0.3f;
        it->e.Local().position = glm::mix(it->from, it->to, std::min(1.0f, it->t));
        it->e.Get<ParticleEmitterComponent>().emitting = it->t < 1.0f;
        it->e.Get<LightComponent>().intensity = it->t < 1.0f ? 5.0f : 0.0f;
        if (it->t > 2.5f) { // its trail has faded
            m_world.DestroyEntity(it->e);
            it = m_bolts.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_floaters.begin(); it != m_floaters.end();) {
        it->age += dt;
        it->pos.y += dt * 0.9f;
        it = it->age > 1.4f ? m_floaters.erase(it) : it + 1;
    }

    for (Unit& u : m_units) {
        glm::vec3 pos = TilePos(u.tile);
        float speed = 0.0f;
        if (!u.path.empty()) { // walking: tile to tile, with a hop where the height changes
            u.walk += dt / kMoveSecondsPerTile;
            while (u.walk >= 1.0f && !u.path.empty()) {
                u.tile = u.path.front();
                u.path.erase(u.path.begin());
                u.walk -= 1.0f;
            }
            pos = TilePos(u.tile);
            if (!u.path.empty()) {
                const glm::vec3 next = TilePos(u.path.front());
                const float hop = std::abs(next.y - pos.y) > 0.1f ? std::sin(u.walk * glm::pi<float>()) * 0.35f : 0.0f;
                const glm::vec3 d = next - pos;
                u.shownYaw += std::remainder(std::atan2(-d.x, -d.z) - u.shownYaw, glm::two_pi<float>()) * std::min(1.0f, dt * 16.0f);
                pos = glm::mix(pos, next, u.walk) + glm::vec3(0.0f, hop, 0.0f);
                speed = 5.0f;
            } else {
                u.walk = 0.0f;
            }
        }
        if (u.path.empty()) u.shownYaw += std::remainder(u.yaw - u.shownYaw, glm::two_pi<float>()) * std::min(1.0f, dt * 12.0f);
        u.root.Local().position = pos;
        u.root.Local().rotation = Yaw(u.shownYaw);
        u.shownHp += (float(u.hp) / float(std::max(1, u.maxHp)) - u.shownHp) * std::min(1.0f, dt * 6.0f);
        if (u.oneShot > 0.0f && u.alive && (u.oneShot -= dt) <= 0.0f) BackToLocomotion(u.model, 0.2f);
        if (u.oneShot <= 0.0f && u.model.Valid()) SetMoveSpeed(u.model, speed);
    }
    if (m_hasTurn) // a gold tile under whoever's turn it is
        if (Unit* u = Find(m_turn); u && u->alive && u->path.empty() && m_markOf[std::size_t(u->tile)] < 0) MarkTile(u->tile, Mark::Turn);

    if (input) { // FFT-style: the view turns in quarter steps
        if (Input::WasKeyPressed(SDL_SCANCODE_Q)) m_yaw -= glm::half_pi<float>();
        if (Input::WasKeyPressed(SDL_SCANCODE_E)) m_yaw += glm::half_pi<float>();
        if (Input::IsMouseDown(MouseButton::Right) && !ImGui::GetIO().WantCaptureMouse) // or drag it round freely
            m_yaw -= Input::MouseDelta().x * 0.006f, m_yawShown = m_yaw;
        if (float w = Input::ScrollDelta(); w != 0.0f) m_zoom = std::clamp(m_zoom * (w > 0 ? 0.9f : 1.1f), 20.0f, 60.0f);
    }
    const float k = 1.0f - std::exp(-dt * 5.0f);
    m_yawShown += (m_yaw - m_yawShown) * k;
    m_zoomShown += (m_zoom - m_zoomShown) * (1.0f - std::exp(-dt * 2.5f)); // the opening swoop, then zooms
    const float pitch = glm::radians(40.0f);
    const glm::vec3 back{std::sin(m_yawShown) * std::cos(pitch), std::sin(pitch), std::cos(m_yawShown) * std::cos(pitch)};
    // Look at the middle of the fight rather than the middle of the field.
    glm::vec3 focus(0.0f);
    int n = 0;
    for (const Unit& u : m_units)
        if (u.alive) focus += u.root.Local().position, ++n;
    focus = n ? focus / float(n) * 0.85f : focus;
    if (m_hasTurn) // the view follows whoever's turn it is
        if (const Unit* u = Find(m_turn); u && u->alive) focus = glm::mix(focus, u->root.Local().position, 0.75f);
    focus.y = 0.8f;
    m_focus = glm::mix(m_focus, focus, 1.0f - std::exp(-dt * 2.0f));
    m_camera.Local().position = m_focus + back * m_zoomShown;
    m_camera.Local().rotation = glm::quatLookAt(-back, glm::vec3(0, 1, 0));
    if (auto* a = m_music.TryGet<AudioSourceComponent>()) a->volume += (m_musicTarget * g_musicVolume - a->volume) * std::min(1.0f, dt * 2.0f);
    m_world.Update(dt);
}

void BattleArena::ViewFrom(glm::vec2 side) {
    if (glm::length(side) < 0.01f) return;
    const float quarter = glm::half_pi<float>();
    float yaw = std::atan2(side.x, side.y); // the camera's back vector is (sin yaw, cos yaw)
    yaw = std::round((yaw - quarter * 0.5f) / quarter) * quarter + quarter * 0.5f; // nearest diagonal
    m_yaw = m_yawShown = yaw;
}

void BattleArena::Render(float aspectRatio) { m_world.Render(aspectRatio); }

bool BattleArena::CameraMatrices(float aspectRatio, glm::mat4& view, glm::mat4& projection, glm::vec3& eye) {
    return m_world.CameraMatrices(aspectRatio, view, projection, eye);
}

std::vector<BattleArena::Label> BattleArena::Labels() const {
    std::vector<Label> out;
    for (const Unit& u : m_units)
        if (u.root.Valid())
            out.push_back({u.root.Local().position + glm::vec3(0.0f, 2.3f, 0.0f), u.label, u.key.side == kMonsters, u.alive,
                           m_hasTurn && u.key == m_turn, u.shownHp, u.hp, u.maxHp});
    return out;
}

} // namespace realms::client
