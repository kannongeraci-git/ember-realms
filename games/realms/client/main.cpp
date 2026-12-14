// Ember Realms - the game client (milestone 4: tactics battles).
//
// Connects to a RealmsServer, shows the shared zone from a high, fixed camera, moves your character
// with prediction (instantly, corrected by the server), shows everyone else smoothly 100 ms in the
// past, with name tags and chat. The zone has regions (town, river, forest, ruins, farms, lake),
// each with its own ambience; a minimap (M) and a banner when you enter a new area. Skeleton groups
// roam the wilds: touch one (or get caught) and a battle bubble opens in the world, and the screen
// swirls into the battle screen (client/Arena.h) for a turn-based tactics fight: on your turn, click a
// blue tile to move and a red-marked enemy to attack (rules in shared/Battle.h; the server decides).
// Walk into anyone's bubble to join their fight.
//
//   Realms [--name Kannon] [--class knight|barbarian|mage|rogue] [--connect 127.0.0.1[:7777]]
//          [--autopilot] (tour the zone by itself, for tests) [--hunt] (autopilot: go after monsters)
//          [--shot file.ppm --shot-at seconds]
//          [--view town|river|forest|ruins|farms|lake] (no server: look at an area, for screenshots)
//          [--view-arena <same areas>] (no server: the battle screen as it looks there)

#include "../shared/Crypto.h"
#include "../shared/Secure.h"
#include "../shared/Shared.h"
#include "Arena.h"
#include "Interior.h"
#include "Doll.h"
#include "Characters.h"
#include "Ground.h"

#include <ember/Ember.h>

#include <SDL.h>
#include <enet/enet.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>
#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <vector>

using namespace ember;
using realms::CharacterClass;
using realms::Msg;
using json = nlohmann::json;
using realms::client::BattleArena;
using realms::client::HiddenPart;
using realms::client::Yaw;

namespace {

std::filesystem::path UserDir() {
    static std::filesystem::path dir = [] {
        char* p = SDL_GetPrefPath("Ember", "Realms");
        std::filesystem::path d = p ? std::filesystem::path(p) : fs::ExecutableDir();
        SDL_free(p);
        return d;
    }();
    return dir;
}

const char* kClassBlurb[] = {"Sword and shield. Takes the hits.", "Two-handed axe. Hits hardest.",
                             "Staff and spells. Strikes from afar.", "Twin knives. Fast, strikes from behind.",
                             "Crossbow. Shoots furthest of all; frail up close."};
struct Sample {
    double tick;
    glm::vec2 pos;
    float yaw, speed;
};

struct Avatar {
    std::uint16_t id = 0;
    std::string name;
    CharacterClass cls = CharacterClass::Knight;
    int level = 1;
    realms::Look look = 0; // how they look
    realms::MaskArt mask = realms::MaskArt::Default(); // their mask (worn if the look says so)
    realms::client::Worn worn;                        // what they wear that shows (helmet, weapon, shield)
    Entity root, model;
    std::deque<Sample> samples; // remote players: snapshots to interpolate between
    float shownYaw = 0.0f;
    bool seen = false;          // received a position yet
    float cheer = 0.0f;         // seconds left of a victory cheer
};

constexpr float kBuildRange = 110.0f; // bubbles further away than this show only on the minimap
constexpr float kSwirlSeconds = 0.6f; // each half of the swirl into (and out of) the battle screen

struct MonsterView {
    std::uint16_t id = 0;
    realms::MonsterKind kind = realms::MonsterKind::Warrior;
    bool elite = false; // a champion
    bool boss = false;  // the crypt's boss
    Entity root, model;
    std::deque<Sample> samples;
    float shownYaw = 0.0f;
    std::uint32_t lastTick = 0; // the last snapshot it was in
    bool visible = true;
    float dying = -1.0f;        // >= 0: playing its death, seconds so far
};

struct BattleView {
    std::uint16_t id = 0;
    glm::vec2 centre{0.0f};
    float radius = 6.0f, timeLeft = 0.0f, age = 0.0f;
    float ending = -1.0f; // >= 0: closing, seconds so far
    std::vector<std::uint16_t> players, monsters;
    Entity root, cage;          // the bubble as the open world sees it
    realms::BattleField field;  // the battleground (the battle screen builds it)
};

} // namespace

// ==========================================================================================
class RealmsClient final : public Application {
public:
    RealmsClient(ApplicationDesc desc, int argc, char** argv) : Application(std::move(desc), argc, argv) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view a = argv[i];
            if (i + 1 < argc && a == "--name") m_cmdName = argv[++i];
            else if (i + 1 < argc && a == "--class") m_cmdClass = argv[++i];
            else if (i + 1 < argc && a == "--connect") m_cmdConnect = argv[++i];
            else if (i + 1 < argc && a == "--account") m_cmdAccount = argv[++i];   // (with --connect: log in as; default: the --name)
            else if (i + 1 < argc && a == "--password") m_cmdPassword = argv[++i]; // (default: "dev")
            else if (a == "--heroes") m_stopAtHeroes = true; // (test: with --connect, stop at the hero list)
            else if (i + 1 < argc && a == "--say") m_cmdSay.push_back(argv[++i]); // (test: typed into chat once in the realm, a second apart)
            else if (a == "--autopilot") m_autopilot = true;
            else if (a == "--hunt") m_autopilot = m_hunt = true;
            else if (a == "--pick-test") m_autopilot = m_hunt = m_pickTest = true; // ...and fight by clicking tiles
            else if (a == "--escape-test") m_autopilot = m_hunt = m_pickTest = m_escapeTest = true; // ...and run away
            else if (a == "--shot-turn") m_shotOnTurn = true;
            else if (i + 1 < argc && a == "--menu") m_showSheet = m_menuTabPending = true, m_menuTab = std::atoi(argv[++i]); // test: the menu open on a tab
            else if (a == "--sheet") m_showSheet = true;
            else if (a == "--create") m_testCreate = true;
            else if (i + 1 < argc && a == "--create-tab") m_cmdCreateTab = std::atoi(argv[++i]); // test: 0 look, 1 abilities
            else if (a == "--gather-test") m_autopilot = m_gatherTest = true; // test: go round the resources
            else if (i + 1 < argc && a == "--hour") m_hourFixed = float(std::atof(argv[++i])); // test: a fixed time of day (0 to 24)
            else if (a == "--quest-look") m_autopilot = m_questTest = m_questLook = true; // test: to the quest-giver and talk (and stay)
            else if (a == "--quest-test") m_autopilot = m_questTest = true; // test: to the quest-giver, take every quest, then hunt
            else if (a == "--travel-test") m_autopilot = m_travelTest = true; // test: walk to the road out and take it (to the other zone)
            else if (i + 1 < argc && a == "--view-dark") m_viewDark = true, m_view = argv[++i]; // test: look at the Darkwood (town | gate | hollow | oak | bog | ring | rim)
            else if (a == "--crypt-test") m_autopilot = m_hunt = m_cryptTest = true; // test: down into the crypt, to the boss, the hoard and home
            else if (i + 1 < argc && a == "--view-root") m_viewRoot = true, m_view = argv[++i]; // test: look at the Rootdeep (hall | boss | hoard)
            else if (i + 1 < argc && a == "--view-sand") m_viewSand = true, m_view = argv[++i]; // test: look at the Sunscar (town | gate | pyramid | oasis | dunes | bones | caravan | rim)
            else if (i + 1 < argc && a == "--view-tomb") m_viewTomb = true, m_view = argv[++i]; // test: look at the Buried Tomb (hall | boss | hoard)
            else if (i + 1 < argc && a == "--view-crypt") m_viewCrypt = true, m_view = argv[++i]; // test: look at the crypt (hall | boss | hoard)
            else if (i + 1 < argc && a == "--enter-test") m_enterTest = std::atoi(argv[++i]), m_autopilot = m_enterTest == 3; // (3: walks to the shop, buys twice)
            else if (i + 1 < argc && a == "--view-inside") m_viewInside = std::atoi(argv[++i]), m_view = "town"; // test: 1 = the inn, 2 = the smith's // test: open on the character creation screen
            else if (a == "--mask-editor") m_maskEditor = true; // test: the creator with the mask painter open
            else if (i + 1 < argc && a == "--look") m_cmdLook = std::strtoull(argv[++i], nullptr, 10); // test: the character window open                       // screenshot on our second turn
            else if (a == "--shot-battle") m_shotOnBattle = true; // test: screenshot some seconds into the first battle
            else if (i + 1 < argc && a == "--shot-battle-at") m_shotOnBattle = true, m_shotBattleDelay = float(std::atof(argv[++i]));
            else if (a == "--shot-swirl") m_shotOnBattle = m_shotSwirl = true; // test: screenshot mid-swirl
            else if (a == "--no-render") m_noRender = true;
            else if (a == "--walk-south") m_walkSouth = true; // test: walk towards the camera
            else if (i + 1 < argc && a == "--shot") m_shotPath = argv[++i];
            else if (i + 1 < argc && a == "--shot-at") m_shotAt = float(std::atof(argv[++i]));
            else if (i + 1 < argc && a == "--view") m_view = argv[++i];
            else if (i + 1 < argc && a == "--view-arena") m_view = argv[++i], m_viewArena = true; // test: a battle screen there
        }
    }

protected:
    // Login: the account form. Connecting: logging in. Account: logged in, choosing a hero. Playing: in the realm.
    enum class State { Login, Connecting, Account, Playing, Disconnected };

    // A line of chat, and a member of your party (as the server sends them).
    struct ChatLine {
        std::string who, text;
        float time;
        realms::ChatChannel channel = realms::ChatChannel::System;
    };
    struct PartyMember {
        std::uint16_t id = 0;
        std::string name;
        int cls = 0, level = 1, hp = 1, maxHp = 1, realm = 0;
        glm::vec2 pos{0.0f};
        std::uint16_t battle = 0;
    };

    // A hero on the account's list (or, before accounts, kept on this computer).
    struct Hero {
        std::string name;
        int cls = 0;
        realms::Look look = 0;
        std::array<std::uint8_t, 6> abilities{}; // as bought (0s: the class's spread)
        std::string mask;                          // their mask's art (MaskArt::Hex; empty: the plain one)
        int level = 1;                             // (from the server)
        realms::client::Worn worn;                 // what they wear that shows
        bool needsLook = false;                    // from before accounts: its look is on this computer
    };

    // --------------------------------------------------------------------------------------
    void OnInit() override {
        SetQuitOnEscape(false);
        GetWindow().SetIcon("assets/icon.png");
        if (enet_initialize() != 0) throw std::runtime_error("could not start networking");
        LoadSettings();
        LoadOptions();
        ApplyOptions();
        if (!m_cmdName.empty()) m_name = m_cmdName;
        if (!m_cmdClass.empty())
            for (int c = 0; c < int(CharacterClass::Count); ++c)
                if (SDL_strcasecmp(m_cmdClass.c_str(), realms::ClassName(CharacterClass(c))) == 0) m_class = c;
        if (!m_cmdConnect.empty()) {
            m_address = m_cmdConnect;
            m_account = !m_cmdAccount.empty() ? m_cmdAccount : realms::CleanAccount(m_name).empty() ? m_name + "_test" : m_name; // (tests: in as the named hero, making things as needed)
            m_password = !m_cmdPassword.empty() ? m_cmdPassword : "dev";
            m_autoPlay = true;
        }
        if (m_cmdLook) m_look = *m_cmdLook;
        if (m_testCreate) StartCreating(), m_draft.name = m_name, m_draft.cls = m_class, m_draft.look = m_look, DraftClassSpread(), m_createTab = m_cmdCreateTab;
        InitUi();
        if (m_viewCrypt) m_realm = m_realmWant = realms::Realm::Crypt, m_zone = realms::Zone(1337, m_realm);
        if (m_viewRoot) m_home = realms::Realm::Darkwood, m_realm = m_realmWant = realms::Realm::Rootdeep, m_zone = realms::Zone(1337, m_realm);
        if (m_viewDark) m_realm = m_realmWant = m_home = realms::Realm::Darkwood, m_zone = realms::Zone(1337, m_realm);
        if (m_viewSand) m_realm = m_realmWant = m_home = realms::Realm::Sunscar, m_zone = realms::Zone(1337, m_realm);
        if (m_viewTomb) m_home = realms::Realm::Sunscar, m_realm = m_realmWant = realms::Realm::Tomb, m_zone = realms::Zone(1337, m_realm);
        BuildZone();
        if (!m_cmdConnect.empty()) Connect(false);
    }

    void OnShutdown() override {
        if (m_discoveredDirty) SaveSettings(); // keep the map found so far
        if (m_peer) {
            enet_peer_disconnect_now(m_peer, 0);
            m_peer = nullptr;
        }
        if (m_host) enet_host_destroy(m_host);
        enet_deinitialize();
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }

    void OnEvent(const SDL_Event& e) override { ImGui_ImplSDL2_ProcessEvent(&e); }

    void OnUpdate(float dt) override {
        UpdateDaylight();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ImGui::GetIO().FontGlobalScale = std::clamp(float(GetWindow().Height()) / 900.0f, 0.75f, 1.6f) * m_opt.uiScale;
        m_clock += dt;

        PumpNetwork();
        if (m_state == State::Playing) {
            m_inputClock += dt;
            int steps = 0;
            while (m_inputClock >= realms::kTickDt && steps++ < 4) { // fixed 30 Hz, like the server
                m_inputClock -= realms::kTickDt;
                SendInput();
            }
            if (steps >= 4) m_inputClock = 0.0f;
            m_serverTick += double(dt) * realms::kTickRate; // our running estimate of the server's clock
            if (m_autopilot && (m_testLog += dt) >= 5.0f) { // test mode: how good is the prediction?
                m_testLog = 0.0f;
                EMBER_INFO("Net test: {} players visible, {:.0f} snapshots/s, in {:.1f} KB/s, out {:.2f} KB/s, {} unconfirmed moves, "
                           "biggest correction {:.3f} m, ping {} ms",
                           m_avatars.size(), m_snapRate, m_kbIn, m_kbOut, m_pending.size(), m_maxCorrection, m_peer ? m_peer->roundTripTime : 0);
                m_maxCorrection = 0.0f;
            }
            UpdateAvatars(dt);
            UpdateMonsters(dt);
            UpdateRegion(dt);
        } else {
            m_orbit += dt * 0.06f;
        }
        UpdatePreview(dt);
        UpdateCamera(dt);
        UpdateBattles(dt);
        UpdateSwirl(dt);
        if (m_viewArena && !m_arena)
            if (auto at = ViewTarget(m_view)) {
                const realms::BattleField field = realms::BattleField::Make(m_zone, m_zone.WalkPoint(*at), 7);
                m_arena = std::make_unique<BattleArena>(m_zone, field, 7);
                EMBER_INFO("Battle screen preview: {} arena", realms::client::ThemeName(m_arena->Theme()));
            }
        UpdateAmbience(dt);
        m_world.Update(dt);
        UpdateArena(dt); // after the world: the battle screen's camera is the one we listen from
        if (m_viewInside && !m_interior) m_interior = std::make_unique<realms::client::Interior>(realms::Place(m_viewInside), CharacterClass(m_class), m_look, m_mask, Worn());
        UpdatePlace(dt);

        if (m_shotAt > 0.0f && !m_shotTaken && m_clock >= m_shotAt) m_shotTaken = m_takeShot = true;
        DrawUi();
        if (m_noRender) ImGui::EndFrame(); // nothing is drawn this frame
    }

    void OnRender(float) override {
        if (m_dollShown && m_doll) { // the hero in the inventory, drawn off-screen first
            Renderer::BeginFrame();
            Renderer::SetCapture(true);
            m_doll->Render(GetWindow().AspectRatio());
            Renderer::EndFrame();
            Renderer::SetCapture(false);
        }
        Renderer::BeginFrame();
        if (m_arena) m_arena->Render(GetWindow().AspectRatio());
        else if (m_interior) m_interior->Render(GetWindow().AspectRatio());
        else m_world.Render(GetWindow().AspectRatio());
    }

    void OnPostRender() override {
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (m_takeShot && !m_shotPath.empty()) {
            m_takeShot = false;
            Renderer::SaveScreenshot(m_shotPath, GetWindow().Width(), GetWindow().Height());
        }
    }

    // ======================================================================================
    // The zone (built from the same layout the server uses for collision)
    // ======================================================================================
    // Resource nodes: a tree to chop, a rock to quarry, an iron vein, herbs. Gathered ones are hidden until they grow back.
    void BuildNodes() {
        m_nodeEntities.clear();
        m_nodeGone.assign(m_zone.Nodes().size(), 0);
        static const char* greenAssets[] = {"assets/hex/tree_single_B.gltf", "assets/hex/resource_stone.gltf", "assets/hex/rock_single_C.gltf", "assets/hex/waterplant_A.gltf"};
        static const char* sandAssets[] = {"assets/desert/palm_B.glb", "assets/hex/resource_stone.gltf", "assets/desert/sandrock_C.gltf", "assets/hex/waterplant_A.gltf"};
        static const float greenScales[] = {4.6f, 4.0f, 4.4f, 5.5f}, sandScales[] = {1.0f, 4.0f, 4.4f, 5.5f};
        const bool sand = m_zone.Which() == realms::Realm::Sunscar; // (the Sunscar: a palm to chop, a sandstone vein)
        const char* const* assets = sand ? sandAssets : greenAssets;
        const float* scales = sand ? sandScales : greenScales;
        for (std::size_t i = 0; i < m_zone.Nodes().size(); ++i) {
            const realms::ResourceNode& node = m_zone.Nodes()[i];
            Entity root = m_world.CreateEntity(std::format("Node{}", i));
            root.Local().position = {node.pos.x, 0.0f, node.pos.y};
            if (auto model = Assets::LoadModel(assets[int(node.kind)])) {
                Entity e = m_world.Instantiate(*model, "Model", root);
                e.Local().scale = glm::vec3(scales[int(node.kind)]);
                e.Local().rotation = realms::client::Yaw(float(i) * 1.7f);
                if (node.kind == realms::NodeKind::Ore) TintOre(e);
            }
            Entity glint = m_world.CreateEntity("Glint", root); // a sparkle: this one can be gathered
            glint.Local().position = {0.0f, node.kind == realms::NodeKind::Tree ? 1.6f : 0.9f, 0.0f};
            auto sparkle = ParticlePreset("Magic");
            sparkle.rate = 7.0f;
            sparkle.spawnRadius = 0.7f;
            glint.Add<ParticleEmitterComponent>(sparkle);
            m_nodeEntities.push_back(root);
        }
    }
    void GlowCrystal(Entity e) { // its own bright, cold material
        if (auto* mr = e.TryGet<MeshRendererComponent>())
            if (mr->material) {
                auto glass = std::make_shared<Material>(*mr->material);
                glass->Set("u_BaseColor", glm::vec4(0.35f, 0.9f, 1.0f, 1.0f));
                glass->Set("u_Emissive", glm::vec3(0.25f, 0.9f, 1.1f));
                glass->Set("u_RimColor", glm::vec3(0.6f, 1.0f, 1.0f));
                mr->material = glass;
            }
        for (Entity c : e.Children()) GlowCrystal(c);
    }
    void TintOre(Entity e) { // rust-red veins (its own material: the plain rocks stay grey)
        if (auto* mr = e.TryGet<MeshRendererComponent>())
            if (mr->material) {
                if (!m_oreMaterial) {
                    m_oreMaterial = std::make_shared<Material>(*mr->material);
                    m_oreMaterial->Set("u_BaseColor", glm::vec4(1.25f, 0.62f, 0.42f, 1.0f));
                    m_oreMaterial->Set("u_Metallic", 0.6f);
                }
                mr->material = m_oreMaterial;
            }
        for (Entity c : e.Children()) TintOre(c);
    }
    void ShowNodes() {
        for (std::size_t i = 0; i < m_nodeEntities.size() && i < m_nodeGone.size(); ++i)
            if (m_nodeEntities[i].Valid()) SetVisibleDeep(m_nodeEntities[i], !m_nodeGone[i]);
    }
    void SetVisibleDeep(Entity e, bool visible) {
        if (auto* mr = e.TryGet<MeshRendererComponent>()) mr->visible = visible;
        if (auto* pe = e.TryGet<ParticleEmitterComponent>()) pe->emitting = visible;
        for (Entity c : e.Children()) SetVisibleDeep(c, visible);
    }

    // Going into a building and coming back out: a quick fade, and the room is its own little world.
    void UpdatePlace(float dt) {
        if (m_interior) m_interior->Update(dt);
        // Another map (down into the crypt, back up): wait for any battle screen to close, then fade across.
        if (m_realmPending && !m_arena && m_swirlDir == 0 && m_placeFadeDir == 0) m_placeFadeDir = 1;
        if (m_placeFadeDir == 0) return;
        m_placeFade += float(m_placeFadeDir) * dt / 0.28f;
        if (m_placeFadeDir > 0 && m_placeFade >= 1.0f) { // dark: swap what is behind
            m_placeFade = 1.0f;
            m_placeFadeDir = -1;
            if (m_realmPending) SwitchRealm();
            m_place = m_placeWant;
            m_interior.reset();
            if (m_place != realms::Place::World) m_interior = std::make_unique<realms::client::Interior>(m_place, CharacterClass(m_class), m_look, m_mask, Worn());
            m_showSheet = false;
            m_smithTab = 0;
        } else if (m_placeFadeDir < 0 && m_placeFade <= 0.0f) {
            m_placeFade = 0.0f;
            m_placeFadeDir = 0;
        }
    }

    // Onto another map: build it, and stand everyone we know of in it again.
    void SwitchRealm() {
        m_realmPending = false;
        if (m_realm == m_home && m_realmWant != m_realm) m_discoveredValley = m_discovered; // (only the surface's map is kept)
        const bool changed = m_realm != m_realmWant;
        m_realm = m_realmWant;
        if (changed) {
            m_zone = realms::Zone(1337, m_realm);
            BuildZone();
            for (auto& [id, a] : m_avatars) { // the old world took their bodies with it
                a.root = m_world.CreateEntity(std::format("Player{}", id));
                a.model = realms::client::SpawnHero(m_world, a.cls, a.root, a.look, &a.mask, a.worn);
                a.samples.clear();
                a.seen = id == m_myId;
                if (a.root.Valid()) SetVisible(a.root, a.seen);
            }
            m_monsters.clear();
            m_battles.clear();
            m_discovered = m_realm == m_home && !m_discoveredValley.empty() ? m_discoveredValley : std::vector<std::uint8_t>(m_discovered.size(), 0);
            m_discoveredAt = {-99, -99};
            m_camInit = false;
            m_region = m_regionCandidate = realms::Region::Count; // so the banner announces where we are
            EMBER_INFO("Now in {}", realms::RealmName(m_realm));
        }
        m_me.pos = m_mePrev = m_realmAt;
        m_correction = glm::vec2(0.0f);
        m_pending.clear();
    }

    void BuildZone() {
        m_world.Clear();
        m_preview = m_previewModel = Entity{};
        m_previewKey = -1;
        Environment& env = m_world.environment;
        // Late afternoon: a warm, low sun and long shadows; a cool sky fills the shade.
        env.skyZenith = {0.3f, 0.5f, 0.82f};
        env.skyHorizon = {0.86f, 0.8f, 0.72f};
        env.groundColor = {0.3f, 0.33f, 0.22f};
        env.ambientIntensity = 0.5f;
        env.fogDensity = 0.0035f;
        env.exposure = 0.82f;
        env.shadowDistance = 60.0f;
        env.shadows = m_opt.shadows;
        Entity sun = m_world.CreateEntity("Sun");
        sun.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(-0.62f, -0.5f, -0.6f)), glm::vec3(0, 1, 0));
        const bool crypt = !realms::IsSurface(m_zone.Which()), dark = m_zone.Which() == realms::Realm::Darkwood;
        const bool root = m_zone.Which() == realms::Realm::Rootdeep; // (under the Darkwood: green and rotten instead of cold)
        const bool sand = m_zone.Which() == realms::Realm::Sunscar, tomb = m_zone.Which() == realms::Realm::Tomb; // (the desert, and under it: warm)
        sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional,
                                               root ? glm::vec3(0.55f, 0.9f, 0.6f) : tomb ? glm::vec3(1.0f, 0.72f, 0.45f) : crypt ? glm::vec3(0.6f, 0.65f, 1.0f)
                                               : dark ? glm::vec3(0.62f, 0.74f, 0.9f) : sand ? glm::vec3(1.0f, 0.93f, 0.8f) : glm::vec3(1.0f, 0.86f, 0.7f),
                                               root ? 0.6f : tomb ? 0.9f : crypt ? 1.15f : dark ? 0.75f : sand ? 3.2f : 2.8f});
        if (sand) { // the Sunscar: a white-hot sun, a pale sky hazed with dust, warm light thrown up off the sand
            env.skyZenith = {0.3f, 0.55f, 0.9f};
            env.skyHorizon = {0.96f, 0.87f, 0.7f};
            env.groundColor = {0.5f, 0.38f, 0.24f};
            env.ambientIntensity = 0.55f;
            env.fogDensity = 0.0042f;
            env.exposure = 0.7f;
        }
        if (dark) { // the Darkwood: a sunless green dusk under the canopy, mist between the trees
            env.skyZenith = {0.05f, 0.07f, 0.09f};
            env.skyHorizon = {0.16f, 0.2f, 0.19f};
            env.groundColor = {0.07f, 0.09f, 0.06f};
            env.ambientIntensity = 0.5f;
            env.fogDensity = 0.017f;
            env.exposure = 0.95f;
            env.shadowDistance = 45.0f;
        }
        if (crypt) { // underground: cold, dim and close; the torches do the rest
            env.skyZenith = {0.055f, 0.055f, 0.12f};
            env.skyHorizon = {0.075f, 0.06f, 0.12f};
            env.groundColor = {0.06f, 0.05f, 0.09f};
            env.ambientIntensity = 1.25f;
            env.fogDensity = 0.009f;
            env.exposure = 1.0f;
            if (tomb) { // sandstone and dust, gold in the torchlight
                env.skyZenith = {0.07f, 0.05f, 0.03f};
                env.skyHorizon = {0.12f, 0.08f, 0.04f};
                env.groundColor = {0.1f, 0.07f, 0.04f};
                env.ambientIntensity = 1.0f;
                env.fogDensity = 0.011f;
                env.exposure = 1.0f;
            }
            if (root) { // earth and rot: dark loam underfoot, a green haze, witch-lights
                env.skyZenith = {0.03f, 0.06f, 0.035f};
                env.skyHorizon = {0.06f, 0.1f, 0.05f};
                env.groundColor = {0.05f, 0.07f, 0.035f};
                env.ambientIntensity = 0.8f;
                env.fogDensity = 0.016f;
                env.exposure = 0.95f;
            }
            // the hoard, and the crystal that carries you home
            if (auto model = Assets::LoadModel("assets/dungeon/chest_gold.glb")) {
                Entity chest = m_world.Instantiate(*model);
                chest.Local().position = {m_zone.Chest().x, 0.0f, m_zone.Chest().y};
                chest.Local().rotation = realms::client::Yaw(-1.2f);
                chest.Local().scale = glm::vec3(1.5f);
            }
            if (auto model = Assets::LoadModel("assets/hex/rock_single_E.gltf")) {
                Entity crystal = m_world.Instantiate(*model);
                crystal.Local().position = {m_zone.Crystal().x, 0.0f, m_zone.Crystal().y};
                crystal.Local().scale = glm::vec3(3.4f, 15.0f, 3.4f); // a tall shard
                GlowCrystal(crystal);
            }
            for (const glm::vec2 at : {m_zone.Crystal(), m_zone.Chest()}) {
                Entity glow = m_world.CreateEntity("Glow");
                glow.Local().position = {at.x, 1.8f, at.y};
                const bool isCrystal = at == m_zone.Crystal();
                LightComponent light{LightComponent::Type::Point, isCrystal ? glm::vec3(0.3f, 0.9f, 1.0f) : glm::vec3(1.0f, 0.8f, 0.3f), isCrystal ? 9.0f : 5.0f};
                light.range = 14.0f;
                light.flicker = 0.15f;
                glow.Add<LightComponent>(light);
                auto motes = ParticlePreset("Magic");
                motes.rate = isCrystal ? 16.0f : 6.0f;
                motes.spawnRadius = 1.2f;
                glow.Add<ParticleEmitterComponent>(motes);
            }
        }

        // Day and night (UpdateDaylight): remember the zone's daytime light, and hang a lamp by each door that lights at dusk.
        m_sun = sun;
        m_dayEnv = env;
        m_sunDay = *sun.TryGet<LightComponent>();
        m_lamps.clear();
        if (realms::IsSurface(m_zone.Which())) {
            std::vector<glm::vec2> spots = {m_zone.Door(realms::Place::Inn), m_zone.Door(realms::Place::Smith), m_zone.Door(realms::Place::Shop),
                                            m_zone.Giver() + glm::vec2(-1.2f, 0.8f)};
            for (glm::vec2 at : spots) {
                Entity lamp = m_world.CreateEntity("Lamp");
                lamp.Local().position = {at.x, 2.6f, at.y};
                LightComponent light{LightComponent::Type::Point, {1.0f, 0.72f, 0.4f}, 0.0f};
                light.range = 11.0f;
                light.flicker = 0.08f;
                lamp.Add<LightComponent>(light);
                m_lamps.push_back(lamp);
            }
        }
        UpdateDaylight();

        const auto& assets = realms::Zone::Assets();
        std::vector<std::shared_ptr<Model>> models(assets.size());
        for (std::size_t i = 0; i < assets.size(); ++i) {
            models[i] = Assets::LoadModel(assets[i]);
            // The terrain palette is quite yellow; a cool tint makes the grass lusher.
            const std::string& a = assets[i];
            if (models[i] && (a.find("/hex_") != std::string::npos || a.find("/hills_") != std::string::npos ||
                              a.find("/mountain_") != std::string::npos))
                for (auto& m : models[i]->materials)
                    if (m) m->Set("u_BaseColor", root ? glm::vec4(0.34f, 0.27f, 0.2f, 1.0f) : crypt ? glm::vec4(0.6f, 0.48f, 1.1f, 1.0f) : dark ? glm::vec4(0.34f, 0.42f, 0.3f, 1.0f) : glm::vec4(0.78f, 0.98f, 0.74f, 1.0f));
            if (models[i] && dark && a.find("tree") != std::string::npos) // the Darkwood's trees: near black-green
                for (auto& m : models[i]->materials)
                    if (m) m->Set("u_BaseColor", glm::vec4(0.32f, 0.42f, 0.36f, 1.0f));
        }
        auto named = [&](std::string_view n) { return realms::Zone::AssetIndex(n); };
        const int torch = named("torch_lit"), chest = named("chest");
        const int chimneys[] = {named("building_tavern_yellow"), named("building_home_A_yellow"), named("building_home_B_yellow"),
                                named("building_blacksmith_yellow"), named("building_tavern_red"), named("building_blacksmith_red")};
        int smokeCount = 0;
        // Seamless land: plain grass is one mesh (no tile each), and the bevelled rims of the road and
        // river tiles are covered, so no honeycomb shows.
        const int plainTile = named(sand ? "sand_hex" : "hex_grass");
        {
            std::vector<realms::client::HexPatch> patches;
            std::vector<glm::vec2> lake;
            for (int r = 0; r < realms::Zone::kRows; ++r)
                for (int c = 0; c < realms::Zone::kCols; ++c) {
                    const realms::HexCoord h{c, r};
                    const realms::Ground g = m_zone.GroundAt(h);
                    if (g == realms::Ground::Lake) {
                        lake.push_back(m_zone.HexCenter(h));
                        continue;
                    }
                    if (g == realms::Ground::Ice) continue; // (snow, under the Frostwall)
                    const std::uint8_t road = m_zone.RoadEdges(h), river = m_zone.RiverEdges(h);
                    patches.push_back({m_zone.HexCenter(h), (road | river) == 0, road, river});
                }
            const char* tile = sand ? "assets/desert/sand_hex.gltf" : "assets/hex/hex_grass.gltf";
            realms::client::AddSeamlessGround(m_world, patches, tile);
            realms::client::AddRoundLake(m_world, lake, tile); // one round lake instead of seven water hexes
            realms::client::AddFrostwall(m_world, m_zone);
        }
        if (realms::IsSurface(m_zone.Which())) { // the quest-giver on the square: the mayor (a knight), the warden (a rogue)
            Entity giver = m_world.CreateEntity("QuestGiver");
            const glm::vec2 at = m_zone.Giver(), face = m_zone.TownSquare() + glm::vec2(0.0f, 8.0f) - at;
            giver.Local().position = {at.x, 0.0f, at.y};
            giver.Local().rotation = realms::client::Yaw(std::atan2(face.x, face.y));
            realms::client::SpawnHero(m_world, m_zone.Which() == realms::Realm::Darkwood ? CharacterClass::Rogue : m_zone.Which() == realms::Realm::Sunscar ? CharacterClass::Archer : CharacterClass::Knight, giver,
                                      realms::look::kNoHat);
        }
        const int waterTile = named("hex_water");
        for (const realms::Prop& p : m_zone.Props()) {
            const auto& model = models[p.asset];
            if (!model || p.asset == plainTile || (p.asset == waterTile && m_zone.GroundAt(m_zone.HexAt(p.pos)) == realms::Ground::Lake)) continue;
            Entity e = m_world.Instantiate(*model);
            e.Local().position = {p.pos.x, p.y, p.pos.y};
            e.Local().rotation = Yaw(p.yaw);
            e.Local().scale = glm::vec3(p.scale);
            const float top = model->boundsMax.y * p.scale;
            if (p.asset == torch) { // a real flame: fire, a flickering light, a crackle
                Entity flame = m_world.CreateEntity("Flame");
                flame.Local().position = {p.pos.x, top + 0.05f, p.pos.y};
                auto fire = ParticlePreset("Fire");
                fire.rate = 30.0f;
                fire.sizeStart = 0.16f;
                if (root) fire.colorStart = {0.4f, 1.0f, 0.3f, 0.7f}, fire.colorEnd = {0.1f, 0.4f, 0.1f, 0.0f}; // green fire
                flame.Add<ParticleEmitterComponent>(fire);
                LightComponent light{LightComponent::Type::Point, root ? glm::vec3(0.45f, 1.0f, 0.35f) : glm::vec3(1.0f, 0.55f, 0.22f), root ? 7.0f : 6.0f}; // (the Rootdeep: witch-lights)
                light.range = 9.0f;
                light.flicker = 0.5f;
                flame.Add<LightComponent>(light);
                auto& crackle = flame.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.35f, true);
                crackle.minDistance = 1.0f;
                crackle.maxDistance = 9.0f;
            } else if (p.asset == chest) { // treasure glints
                Entity glint = m_world.CreateEntity("Glint");
                glint.Local().position = {p.pos.x, top * 0.8f, p.pos.y};
                auto magic = ParticlePreset("Magic");
                magic.rate = 6.0f;
                magic.spawnRadius = 0.6f;
                magic.colorStart = {1.0f, 0.85f, 0.35f, 1.0f};
                magic.colorEnd = {1.0f, 0.6f, 0.1f, 0.0f};
                glint.Add<ParticleEmitterComponent>(magic);
            } else if (std::find(std::begin(chimneys), std::end(chimneys), int(p.asset)) != std::end(chimneys) && smokeCount++ % 2 == 0) {
                Entity smoke = m_world.CreateEntity("Chimney");
                smoke.Local().position = {p.pos.x, top, p.pos.y};
                auto puff = ParticlePreset("Smoke");
                puff.rate = 4.0f;
                puff.sizeStart = 0.4f;
                puff.sizeEnd = 1.8f;
                puff.colorStart = {0.5f, 0.48f, 0.46f, 0.35f};
                puff.colorEnd = {0.7f, 0.68f, 0.66f, 0.0f};
                puff.gravity = {0.35f, 0.3f, 0.1f};
                puff.lifetimeMax = 5.0f;
                smoke.Add<ParticleEmitterComponent>(puff);
            }
        }

        // Thornwood: fireflies and falling leaves; Mirrormere and the river: drifting motes.
        std::uint32_t seed = 99;
        auto rand01 = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 16777216.0f; };
        int fireflies = 0;
        for (const realms::HexCoord& h : m_zone.WalkableHexes()) {
            const realms::Region region = m_zone.RegionAt(h);
            const glm::vec2 c = m_zone.WalkPoint(h);
            if (region == realms::Region::Forest && rand01() < 0.45f) {
                Entity e = m_world.CreateEntity("Fireflies");
                e.Local().position = {c.x, 1.2f, c.y};
                auto f = ParticlePreset("Magic");
                f.rate = 1.5f;
                f.maxParticles = 12;
                f.lifetimeMin = 3.0f;
                f.lifetimeMax = 5.0f;
                f.spawnRadius = 3.0f;
                f.velocity = {0.0f, 0.1f, 0.0f};
                f.gravity = {0.0f, 0.05f, 0.0f};
                f.sizeStart = f.sizeEnd = 0.05f;
                f.colorStart = {0.75f, 1.0f, 0.3f, 1.0f};
                f.colorEnd = {0.9f, 1.0f, 0.4f, 0.0f};
                f.intensity = 6.0f;
                e.Add<ParticleEmitterComponent>(f);
                ++fireflies;
                if (rand01() < 0.5f) {
                    Entity l = m_world.CreateEntity("Leaves");
                    l.Local().position = {c.x, 5.5f, c.y};
                    auto leaves = ParticlePreset("Dust");
                    leaves.emitting = true;
                    leaves.rate = 1.2f;
                    leaves.maxParticles = 20;
                    leaves.lifetimeMin = 4.0f;
                    leaves.lifetimeMax = 6.0f;
                    leaves.spawnRadius = 3.0f;
                    leaves.velocity = {0.3f, -0.6f, 0.1f};
                    leaves.gravity = {0.15f, -0.15f, 0.0f};
                    leaves.drag = 0.6f;
                    leaves.spin = 3.0f;
                    leaves.sizeStart = leaves.sizeEnd = 0.07f;
                    leaves.colorStart = {0.55f, 0.42f, 0.1f, 1.0f};
                    leaves.colorEnd = {0.45f, 0.3f, 0.08f, 0.0f};
                    leaves.shape = ParticleEmitterComponent::Shape::Soft;
                    l.Add<ParticleEmitterComponent>(leaves);
                }
            }
        }
        EMBER_INFO("Zone: {} props, {} walkable hexes, {} firefly swarms", m_zone.Props().size(), m_zone.WalkableHexes().size(), fireflies);

        // Ambience beds (2D loops): their volumes follow where you are.
        auto bed = [&](const char* clip) {
            Entity e = m_world.CreateEntity(clip);
            auto& a = e.Add<AudioSourceComponent>(clip, 0.0f, true);
            a.spatial = false;
            return e;
        };
        m_bedMeadow = bed("assets/audio/meadow_loop.wav");
        m_bedForest = bed("assets/audio/forest_loop.wav");
        m_bedRiver = bed("assets/audio/river_loop.wav");
        m_bedMusic = bed("assets/audio/town_music.wav");

        BuildNodes();
        m_cameraEntity = m_world.CreateEntity("Camera");
        auto& cam = m_cameraEntity.Add<CameraComponent>();
        cam.fovDegrees = 30.0f; // narrow: close to the flat, diorama look of an isometric game
        cam.farPlane = 500.0f;
        m_world.RefreshTransforms();
    }

    // Ambience: each bed fades towards the level the listener's surroundings call for.
    void UpdateAmbience(float dt) {
        const glm::vec2 here = ListenerPos();
        const realms::Region region = m_zone.RegionAt(here);
        float meadow = 0.5f, forest = 0.0f, music = 0.0f;
        const float townDist = glm::distance(here, m_zone.TownSquare());
        music = std::clamp(1.0f - (townDist - 14.0f) / 16.0f, 0.0f, 1.0f) * 0.55f;
        if (region == realms::Region::Forest) forest = 0.8f, meadow = 0.1f;
        if (region == realms::Region::Town) meadow = 0.25f;
        if (region == realms::Region::Ruins) meadow = 0.2f;
        if (region == realms::Region::Depths) meadow = 0.0f, music = 0.0f; // underground: quiet
        // the river: louder the closer you are to water
        float water = 99.0f;
        const realms::HexCoord h = m_zone.HexAt(here);
        for (int dr = -3; dr <= 3; ++dr)
            for (int dc = -3; dc <= 3; ++dc) {
                const realms::HexCoord n{h.c + dc, h.r + dr};
                const realms::Ground g = m_zone.GroundAt(n);
                if (realms::Zone::InGrid(n) && (g == realms::Ground::River || g == realms::Ground::Bridge || g == realms::Ground::Lake))
                    water = std::min(water, glm::distance(m_zone.HexCenter(n), here));
            }
        const float river = std::clamp(1.0f - (water - 3.0f) / 18.0f, 0.0f, 1.0f) * 0.7f;
        // the battle screen has its own music: the world goes quiet behind it
        m_ambienceVolume += ((m_arena ? 0.0f : m_myBattle ? 0.35f : 1.0f) - m_ambienceVolume) * std::min(1.0f, dt * 2.0f);
        const float k = 1.0f - std::exp(-dt * 1.5f);
        auto fade = [&](Entity e, float target) {
            if (auto* a = e.TryGet<AudioSourceComponent>()) a->volume += (target * m_ambienceVolume - a->volume) * k;
        };
        fade(m_bedMeadow, meadow * m_opt.ambience);
        fade(m_bedForest, forest * m_opt.ambience);
        fade(m_bedRiver, river * m_opt.ambience);
        fade(m_bedMusic, music * m_opt.music);
    }

    glm::vec2 ListenerPos() const {
        if (m_state == State::Playing) return m_me.pos;
        return glm::vec2(m_camFocus.x, m_camFocus.z);
    }

    // Region banners: a big title when you walk into a new area.
    void UpdateRegion(float dt) {
        const realms::Region r = m_zone.RegionAt(m_me.pos);
        if (r != m_regionCandidate) {
            m_regionCandidate = r;
            m_regionHold = 0.0f;
        }
        m_regionHold += dt;
        if (m_regionHold > 0.6f && r != m_region) { // stayed a moment: you've arrived
            m_region = r;
            m_bannerText = realms::RegionName(r, m_realm);
            m_bannerTime = 0.0f;
            Audio::Play("assets/audio/region_chime.wav", 0.5f);
            EMBER_INFO("Entered {}", m_bannerText);
        }
        m_bannerTime += dt;
    }

    std::optional<realms::HexCoord> ViewTarget(const std::string& name) const {
        // (the crypt's halls keep their own fixed spots; the valley's are found from its landmarks)
        static const std::map<std::string, realms::HexCoord> crypt = {{"hall", {9, 9}}, {"boss", {23, 15}}, {"hoard", {26, 15}}};
        static const std::map<std::string, realms::HexCoord> root = {{"hall", {15, 32}}, {"boss", {36, 31}}, {"hoard", {39, 31}}};
        static const std::map<std::string, realms::HexCoord> tomb = {{"hall", {14, 45}}, {"boss", {47, 44}}, {"hoard", {50, 44}}};
        static const std::map<std::string, realms::HexCoord> none;
        const realms::Realm here = m_zone.Which();
        const auto& fixed = here == realms::Realm::Rootdeep ? root : here == realms::Realm::Tomb ? tomb : realms::IsSurface(here) ? none : crypt;
        if (auto it = fixed.find(name); it != fixed.end()) return it->second;
        const realms::Zone& z = m_zone;
        const glm::vec2 town = z.TownSquare();
        const auto nearest = [&](auto&& want, glm::vec2 from) -> std::optional<realms::HexCoord> {
            std::optional<realms::HexCoord> best;
            float bestD = 1e9f;
            for (int r = 0; r < realms::Zone::kRows; ++r)
                for (int c = 0; c < realms::Zone::kCols; ++c)
                    if (want(realms::HexCoord{c, r}))
                        if (const float d = glm::distance(z.HexCenter(c, r), from); d < bestD) bestD = d, best = realms::HexCoord{c, r};
            return best;
        };
        const auto ground = [&](realms::Ground g) { return [&z, g](realms::HexCoord h) { return z.GroundAt(h) == g; }; };
        if (name == "town" || name == "wide") return z.HexAt(town + glm::vec2(0.0f, 14.0f));
        if (name == "inn") return z.HexAt(town);
        if (name == "ruins" || name == "keep") return z.HexAt(z.Gate());
        if (name == "river") return nearest(ground(realms::Ground::Bridge), town);
        if (name == "forest") return nearest(ground(realms::Ground::Forest), town);
        if (name == "farms") return nearest(ground(realms::Ground::Farm), town);
        if (name == "lake") return nearest(ground(realms::Ground::Lake), town);
        if (name == "rim") return nearest([&z](realms::HexCoord h) { return z.IsIceWall(h); }, town);
        if (name == "gate") return z.HexAt(z.TravelGate() + glm::normalize(town - z.TravelGate()) * 8.0f);
        if (name == "eastgate") return z.HexAt(z.Ways().back().pos + glm::normalize(town - z.Ways().back().pos) * 8.0f); // (the Darkwood's road to the Sunscar)
        if (name == "pyramid") return z.HexAt(z.Gate() + glm::vec2(0.0f, 16.0f));
        if (name == "oasis") return z.HexAt(glm::vec2(14.0f, 66.0f));
        if (name == "dunes") return z.HexAt(glm::vec2(60.0f, 70.0f));
        if (name == "bones") return z.HexAt(glm::vec2(-6.0f, -100.0f));
        if (name == "caravan") return z.HexAt(glm::vec2(28.0f, 140.0f));
        const auto region = [&z](realms::Region g) { return [&z, g](realms::HexCoord h) { return z.RegionAt(h) == g && z.Walkable(h); }; };
        if (name == "hollow") return z.HexAt(glm::vec2(-14.0f, -112.0f));
        if (name == "oak") return z.HexAt(glm::vec2(-110.0f, 18.0f));
        if (name == "bog") return nearest(region(realms::Region::Lake), town);
        if (name == "ring") return z.HexAt(glm::vec2(40.0f, 40.0f));
        return std::nullopt;
    }

    realms::client::Worn Worn() const { // what my hero wears that shows
        return {m_gear.equipped[int(realms::ItemSlot::Head)], m_gear.equipped[int(realms::ItemSlot::MainHand)],
                m_gear.equipped[int(realms::ItemSlot::OffHand)], m_gear.equipped[int(realms::ItemSlot::Feet)]};
    }

    Avatar MakeAvatar(std::uint16_t id, const std::string& name, CharacterClass cls, realms::Look dressed, const realms::MaskArt& art,
                      realms::client::Worn worn = {}) {
        Avatar a;
        a.mask = art;
        a.worn = worn;
        a.id = id;
        a.name = name;
        a.cls = cls;
        a.look = dressed;
        a.root = m_world.CreateEntity(std::format("Player{}", id));
        a.model = realms::client::SpawnHero(m_world, cls, a.root, dressed, &a.mask, a.worn);
        return a;
    }

    void SetAvatarPose(Avatar& a, glm::vec2 pos, float yaw, float speed, float dt) {
        if (!a.root.Valid()) return;
        a.root.Local().position = {pos.x, 0.0f, pos.y};
        // turn smoothly to the new facing (shortest way round)
        float d = std::remainder(yaw - a.shownYaw, glm::two_pi<float>());
        a.shownYaw += d * std::min(1.0f, dt * 14.0f);
        a.root.Local().rotation = Yaw(a.shownYaw);
        realms::client::SetMoveSpeed(a.model, speed);
    }

    // ======================================================================================
    // Networking
    // ======================================================================================
    // Log in (or make the account: makeAccount) with m_account and m_password at m_address.
    void Connect(bool makeAccount) {
        m_account = realms::CleanAccount(m_account);
        m_makeAccount = makeAccount;
        m_travelling = false;
        SaveSettings();
        std::string host = m_address;
        std::uint16_t port = realms::kDefaultPort;
        if (auto colon = host.find(':'); colon != std::string::npos) {
            port = std::uint16_t(std::atoi(host.c_str() + colon + 1));
            host = host.substr(0, colon);
        }
        ConnectTo(host, port);
    }

    // Open the link to a server (the handshake starts when it answers: PumpNetwork).
    void ConnectTo(const std::string& host, std::uint16_t port) {
        m_session = {};
        m_linkHost = host;
        m_linkAddr = std::format("{}:{}", host, port);
        if (!m_host) m_host = enet_host_create(nullptr, 1, realms::kChannelCount, 0, 0);
        ENetAddress address{};
        if (!m_host || enet_address_set_host(&address, host.c_str()) != 0) {
            Fail(std::format("Couldn't find the server \"{}\".", host));
            return;
        }
        address.port = port;
        m_peer = enet_host_connect(m_host, &address, realms::kChannelCount, 0);
        m_state = State::Connecting;
        m_connectTimer = 0.0f;
        m_status = std::format("Connecting to {}:{}...", host, port);
    }

    // Logged in and choosing a hero: what the hero screen lists (Msg::Heroes).
    void ReadHeroes(realms::Reader& r) {
        const std::string account = r.Str();
        const int pick = r.U8();
        const int n = r.U8();
        std::vector<Hero> heroes;
        for (int i = 0; i < n; ++i) {
            Hero h;
            h.name = r.Str();
            h.cls = std::min<int>(r.U8(), int(CharacterClass::Count) - 1);
            h.level = r.U8();
            h.look = realms::Look(r.U32()) | (realms::Look(r.U32()) << 32);
            std::uint8_t maskBytes[realms::MaskArt::kBytes];
            for (std::uint8_t& v : maskBytes) v = r.U8();
            h.mask = realms::MaskArt::Read(maskBytes).Hex();
            h.worn.head = r.U8(), h.worn.main = r.U8(), h.worn.off = r.U8(), h.worn.feet = r.U8();
            h.needsLook = r.U8() != 0;
            heroes.push_back(h);
        }
        if (!r.Ok()) return;
        const bool first = m_state != State::Account;
        m_accountName = account;
        m_heroes = std::move(heroes);
        m_state = State::Account;
        if (pick != 255) m_hero = pick;
        else if (first) { // the one played last time on this computer, if it's here
            m_hero = m_heroes.empty() ? -1 : 0;
            for (int i = 0; i < int(m_heroes.size()); ++i)
                if (m_heroes[std::size_t(i)].name == m_name && m_heroes[std::size_t(i)].cls == m_class) m_hero = i;
        }
        m_hero = m_heroes.empty() ? -1 : std::clamp(m_hero, 0, int(m_heroes.size()) - 1);
        m_creating = false;
        m_waiting = false;
        if (first) m_status.clear();
        // Heroes from before accounts: their looks were kept on this computer. Send them up (once).
        for (int i = 0; i < int(m_heroes.size()); ++i) {
            const Hero& h = m_heroes[std::size_t(i)];
            if (!h.needsLook || m_lookSent.contains(h.name)) continue;
            for (const Hero& old : m_oldHeroes)
                if (old.name == h.name && old.cls == h.cls) {
                    m_lookSent.insert(h.name);
                    SendHeroLook(i, old.look, realms::MaskArt::FromHex(old.mask));
                }
        }
        if (m_autoPlay && m_stopAtHeroes && !m_heroes.empty()) m_autoPlay = false;
        if (m_autoPlay) { // (tests: straight in as --name the --class, making it if it isn't there)
            for (int i = 0; i < int(m_heroes.size()); ++i)
                if (m_heroes[std::size_t(i)].name == realms::CleanName(m_name) && m_heroes[std::size_t(i)].cls == m_class) {
                    m_autoPlay = false;
                    m_hero = i;
                    return PlayHero();
                }
            if (!m_autoMade) {
                m_autoMade = true;
                Hero h;
                h.name = realms::CleanName(m_name), h.cls = m_class, h.look = m_look, h.abilities = m_abilities, h.mask = m_mask.Hex();
                if (h.abilities[0] == 0) {
                    std::uint8_t spread[6];
                    realms::ClassAbilities(CharacterClass(h.cls), spread);
                    std::copy(std::begin(spread), std::end(spread), h.abilities.begin());
                }
                SendCreateHero(h);
            }
        }
    }

    void SendCreateHero(const Hero& h) {
        realms::Writer w(Msg::HeroCreate);
        w.Str(h.name, realms::kNameMax);
        w.U8(std::uint8_t(h.cls));
        w.U32(std::uint32_t(h.look));
        w.U32(std::uint32_t(h.look >> 32));
        for (std::uint8_t v : h.abilities) w.U8(v);
        std::uint8_t maskBytes[realms::MaskArt::kBytes];
        realms::MaskArt::FromHex(h.mask).Write(maskBytes);
        for (std::uint8_t v : maskBytes) w.U8(v);
        Send(w, true);
        m_waiting = true;
    }
    void SendHeroLook(int index, realms::Look look, const realms::MaskArt& mask) {
        realms::Writer w(Msg::HeroEdit);
        w.U8(std::uint8_t(index));
        w.U32(std::uint32_t(look));
        w.U32(std::uint32_t(look >> 32));
        std::uint8_t maskBytes[realms::MaskArt::kBytes];
        mask.Write(maskBytes);
        for (std::uint8_t v : maskBytes) w.U8(v);
        Send(w, true);
        m_waiting = true;
    }
    void PlayHero() {
        if (m_hero < 0 || m_hero >= int(m_heroes.size())) return;
        const Hero& h = m_heroes[std::size_t(m_hero)];
        m_name = h.name, m_class = h.cls, m_look = h.look, m_abilities = h.abilities, m_mask = realms::MaskArt::FromHex(h.mask);
        SaveSettings();
        realms::Writer w(Msg::HeroPlay);
        w.U8(std::uint8_t(m_hero));
        Send(w, true);
        m_waiting = true;
        m_status = "Entering the realm...";
    }
    void LeaveRealm() {
        if (m_discoveredDirty) SaveSettings();
        realms::Writer w(Msg::LeaveWorld);
        Send(w, true);
        ClearPlayers();
        Input::SetRelativeMouse(false);
        m_state = State::Account;
        m_waiting = true; // (until the list comes)
        m_status.clear();
        m_heroListShown = true;
    }
    void LogOut() {
        if (m_peer) enet_peer_disconnect(m_peer, 0);
        m_peer = nullptr;
        ClearPlayers();
        m_state = State::Login;
        m_heroes.clear();
        m_hero = -1;
        m_creating = false;
        m_password.clear();
        m_status.clear();
    }

    void Fail(std::string why) {
        m_state = State::Disconnected;
        m_waiting = false;
        m_creating = false;
        m_heroes.clear();
        if (m_loginMode == 1 || why.find("Create account") != std::string::npos) m_loginModeSet = true;
        m_status = std::move(why);
        if (m_peer) enet_peer_reset(m_peer);
        m_peer = nullptr;
        ClearPlayers();
        Input::SetRelativeMouse(false);
    }

    void ClearPlayers() {
        for (auto& [id, a] : m_avatars)
            if (a.root.Valid()) m_world.DestroyEntity(a.root);
        m_avatars.clear();
        for (auto& [id, mv] : m_monsters)
            if (mv.root.Valid()) m_world.DestroyEntity(mv.root);
        m_monsters.clear();
        for (auto& [id, b] : m_battles)
            if (b.root.Valid()) m_world.DestroyEntity(b.root);
        m_battles.clear();
        m_myBattle = m_inBattleUi = 0;
        m_fight = {};
        CloseArena();
        m_swirl = 0.0f;
        m_swirlDir = 0;
        m_me.locked = false;
        m_myId = 0;
        m_pending.clear();
        m_party.clear();
        m_partyLeader = 0;
        m_invite = {};
    }

    void Send(const realms::Writer& w, bool reliable) {
        if (!m_peer) return;
        const auto& d = w.Data();
        const std::vector<std::uint8_t> sealed = m_session.ready ? m_session.Seal(d.data(), d.size()) : d; // (only the handshake goes in the clear)
        m_bytesOut += sealed.size();
        enet_peer_send(m_peer, reliable ? realms::kReliable : realms::kUnreliable,
                       enet_packet_create(sealed.data(), sealed.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0));
    }

    void PumpNetwork() {
        if (!m_host) return;
        if (m_state == State::Connecting && (m_connectTimer += ImGui::GetIO().DeltaTime) > 6.0f) {
            Fail(m_travelling ? std::format("{}'s server didn't answer. Is it running (and its port open)?", realms::RealmName(m_travelTo))
                              : "The server didn't answer. Is it running, and is the address right?");
            return;
        }
        ENetEvent ev;
        while (m_host && enet_host_service(m_host, &ev, 0) > 0) {
            switch (ev.type) {
                case ENET_EVENT_TYPE_CONNECT: { // first, a private link: our one-time key (the server answers with its own: Handshake)
                    m_once = realms::secure::KeyPair::Make();
                    realms::Writer w(Msg::Secure);
                    w.U16(realms::kProtocolVersion);
                    for (std::uint8_t b : m_once.pub) w.U8(b);
                    Send(w, true);
                    if (!m_travelling) m_status = "Making a private link...";
                    break;
                }
                case ENET_EVENT_TYPE_RECEIVE:
                    m_bytesIn += ev.packet->dataLength;
                    Receive(ev.packet->data, ev.packet->dataLength);
                    enet_packet_destroy(ev.packet);
                    break;
                case ENET_EVENT_TYPE_DISCONNECT:
                    m_peer = nullptr;
                    if (m_state != State::Disconnected && m_state != State::Login)
                        Fail(m_state == State::Playing || m_state == State::Account ? "Lost the connection to the server." : "The server closed the connection.");
                    break;
                default: break;
            }
        }
        // bandwidth meter
        if ((m_netClock += ImGui::GetIO().DeltaTime) >= 1.0f) {
            m_kbIn = float(m_bytesIn) / 1024.0f / m_netClock;
            m_kbOut = float(m_bytesOut) / 1024.0f / m_netClock;
            m_snapRate = float(m_snapshots) / m_netClock;
            m_bytesIn = m_bytesOut = 0;
            m_snapshots = 0;
            m_netClock = 0.0f;
        }
    }

    void Receive(const std::uint8_t* data, std::size_t size) {
        if (m_session.ready) { // everything after the handshake is sealed: open it, or drop it
            std::vector<std::uint8_t> plain;
            if (m_session.Open(data, size, plain)) ReceiveOpen(plain.data(), plain.size());
            return;
        }
        Handshake(data, size);
    }

    // The server's answer to our key: check it's the server we know at this address (its key is remembered the
    // first time: settings.json "servers"), then log in, or arrive with our ticket from the other zone.
    void Handshake(const std::uint8_t* data, std::size_t size) {
        realms::Reader r(data, size);
        const auto type = Msg(r.U8());
        if (type == Msg::Reject) return Fail(r.Str());
        if (type != Msg::SecureOk) return;
        realms::secure::Key pub{}, once{};
        std::uint8_t check[16];
        for (std::uint8_t& b : pub) b = r.U8();
        for (std::uint8_t& b : once) b = r.U8();
        for (std::uint8_t& b : check) b = r.U8();
        if (!r.Ok()) return;
        bool ok = false;
        const realms::secure::Session session = realms::secure::Session::Client(m_once, pub, once, check, ok);
        if (!ok) return Fail("The server failed its security check, so you weren't logged in (something between you and it may be meddling).");
        if (!m_settings.is_object()) m_settings = json::object();
        const std::string hex = realms::secure::Hex(pub);
        const std::string known = m_settings.contains("servers") && m_settings["servers"].contains(m_linkAddr) ? m_settings["servers"][m_linkAddr].get<std::string>() : "";
        if (!known.empty() && known != hex && !(m_trustAddr == m_linkAddr && m_trustKey == hex)) {
            realms::secure::Key old{};
            realms::secure::FromHex(known, old);
            m_untrustedAddr = m_linkAddr, m_untrustedKey = hex;
            return Fail(std::format("The server at {} isn't the one you played on before: its key was {}, now it's {}. If its owner moved or reinstalled it, "
                                    "choose \"Trust it\" below. If not, someone may be pretending to be it.",
                                    m_linkAddr, realms::secure::Fingerprint(old), realms::secure::Fingerprint(pub)));
        }
        if (known != hex) { // first visit (or trusted again): remember it
            m_settings["servers"][m_linkAddr] = hex;
            SaveSettings();
        }
        m_trustAddr.clear(), m_trustKey.clear();
        m_session = session;
        if (m_travelling) {
            realms::Writer w(Msg::Arrive);
            for (std::uint8_t b : m_ticket) w.U8(b);
            Send(w, true);
        } else {
            realms::Writer hello(Msg::Hello);
            hello.U16(realms::kProtocolVersion);
            hello.Str(m_account, realms::kNameMax);
            Send(hello, true);
            m_status = "Logging in...";
        }
    }

    void ReceiveOpen(const std::uint8_t* data, std::size_t size) {
        realms::Reader r(data, size);
        const auto type = Msg(r.U8());
        switch (type) {
            case Msg::Travel: { // over to the other zone's server: drop this link, open that one, and show our ticket
                const auto realm = realms::Realm(r.U8());
                std::string host = r.Str();
                const std::uint16_t port = r.U16();
                for (std::uint8_t& b : m_ticket) b = r.U8();
                if (!r.Ok()) break;
                if (host.empty()) host = m_linkHost;
                SaveSettings(); // (the map so far)
                if (m_peer) enet_peer_disconnect_now(m_peer, 0);
                m_peer = nullptr;
                ClearPlayers();
                m_travelling = true;
                m_travelTo = realm;
                m_travelClock = 0.0f;
                ++m_travelHops;
                ConnectTo(host, port);
                m_status = std::format("Taking the road to {}...", realms::RealmName(realm));
                break;
            }
            case Msg::Welcome: {
                m_myId = r.U16();
                m_serverTick = double(r.U32());
                m_me.pos.x = r.F32();
                m_me.pos.y = r.F32();
                const auto home = realms::Realm(r.U8());
                m_me.yaw = glm::pi<float>();
                const bool arrived = m_travelling;
                m_travelling = false;
                m_state = State::Playing;
                m_playingSince = m_clock;
                m_seq = 0;
                m_pending.clear();
                m_chat.clear();
                AddChat("", "Welcome to the realm! WASD to move, Shift to run, Q/E or right-drag to turn the view, C character, I inventory, Tab map, H help.");
                AddChat("", "Skeletons roam the wilds: touch one to fight.");
                m_mePrev = m_me.pos;
                m_creating = false;
                m_place = m_placeWant = realms::Place::World;
                m_interior.reset();
                m_chestKey = m_realmPending = false;
                if (arrived) AddChat("", home == realms::Realm::Sunscar ? std::string("The trees end, and the heat hits you: the Sunscar.")
                                                                        : std::format("You come out of the trees into {}.", realms::RealmName(home)));
                m_home = realms::IsSurface(home) ? home : realms::Realm::Valley;
                if (m_realm != m_home || m_zone.Which() != m_home) { // (another zone, or left underground last time)
                    m_realm = m_realmWant = m_home;
                    m_zone = realms::Zone(1337, m_realm);
                    m_nodeGone.assign(m_zone.Nodes().size(), 0);
                    BuildZone();
                }
                m_discoveredValley.clear();
                LoadDiscovered();
                m_region = m_regionCandidate = realms::Region::Count;
                break;
            }
            case Msg::Reject: Fail(r.Str()); break;
            case Msg::Challenge: { // log in, or make the account
                const bool known = r.U8() != 0;
                realms::crypto::Salt salt{}, nonce{};
                for (std::uint8_t& b : salt) b = r.U8();
                for (std::uint8_t& b : nonce) b = r.U8();
                if (!r.Ok()) break;
                if (m_autoPlay) m_makeAccount = !known; // (tests: whichever it needs)
                if (known && m_makeAccount) {
                    Fail(std::format("The account name {} is taken. Log in to it, or choose another name.", m_account));
                    break;
                }
                if (!known && !m_makeAccount) {
                    Fail(std::format("There's no account called {} yet. Choose \"Create account\" to make it.", m_account));
                    m_loginMode = 1;
                    break;
                }
                const realms::crypto::Digest key = realms::crypto::AccountKey(m_password, salt, m_account);
                realms::Writer w(Msg::Login);
                w.U8(m_makeAccount ? 1 : 0);
                const realms::crypto::Digest send = m_makeAccount ? key : realms::crypto::Proof(key, nonce);
                for (std::uint8_t b : send) w.U8(b);
                Send(w, true);
                m_status = m_makeAccount ? "Making your account..." : "Logging in...";
                break;
            }
            case Msg::Heroes: ReadHeroes(r); break;
            case Msg::Notice: {
                m_status = r.Str();
                m_waiting = false;
                if (m_state == State::Playing) AddChat("", m_status);
                break;
            }
            case Msg::WorldBoss: { // the zone's world boss: coming, up (and how hurt), or gone
                WorldBossView wb;
                wb.phase = r.U8();
                wb.pos.x = r.F32();
                wb.pos.y = r.F32();
                wb.seconds = float(r.U16());
                wb.hp = r.U16();
                wb.maxHp = r.U16();
                wb.fighting = r.U8();
                wb.at = ImGui::GetTime();
                if (!r.Ok()) break;
                m_wb = wb;
                if (wb.phase) Tip("worldboss", std::format("{}: a world boss. Every hero in the zone can fight it, up to 8 at a time; its wounds stay from one "
                                                           "fight to the next, and everyone who hurts it shares its hoard. Look for the red mark on the map.",
                                                           realms::WorldBossName(m_home)));
                break;
            }
            case Msg::Clock: { // the server's clock: the realm's time of day
                const std::uint32_t server = r.U32();
                if (r.Ok()) m_clockOffset = std::int64_t(std::int32_t(server - std::uint32_t(std::time(nullptr))));
                break;
            }
            case Msg::Quests: { // the quests we've taken, and how far along they are
                std::vector<QuestHeld> held(static_cast<std::size_t>(realms::QuestCount()));
                const int n = r.U8();
                for (int i = 0; i < n; ++i) {
                    const int id = r.U8(), state = r.U8(), count = r.U16();
                    if (id < realms::QuestCount()) held[std::size_t(id)] = {realms::QuestState(std::min(state, 3)), count};
                }
                if (r.Ok()) m_quests = std::move(held);
                break;
            }
            case Msg::Shop: { // what's on the shop's shelves now
                const std::uint32_t restock = r.U32();
                const int n = r.U8();
                std::vector<std::uint8_t> stock;
                for (int i = 0; i < n; ++i) stock.push_back(r.U8());
                if (r.Ok()) m_shopStock = std::move(stock), m_shopRestock = float(restock);
                break;
            }
            case Msg::PlayerInfo: {
                const std::uint16_t id = r.U16();
                const std::string name = r.Str();
                const auto cls = CharacterClass(std::min<std::uint8_t>(r.U8(), std::uint8_t(CharacterClass::Count) - 1));
                const int level = r.U8();
                const realms::Look dressed = realms::Look(r.U32()) | (realms::Look(r.U32()) << 32);
                std::uint8_t maskBytes[realms::MaskArt::kBytes];
                for (std::uint8_t& v : maskBytes) v = r.U8();
                realms::client::Worn worn;
                worn.head = r.U8();
                worn.main = r.U8();
                worn.off = r.U8();
                worn.feet = r.U8();
                if (!r.Ok()) break;
                const realms::MaskArt art = realms::MaskArt::Read(maskBytes);
                if (auto known = m_avatars.find(id); known != m_avatars.end()) { // they levelled up, or changed their gear
                    Avatar& k = known->second;
                    k.level = level;
                    if (!(k.worn == worn)) {
                        k.worn = worn;
                        if (k.model.Valid()) {
                            realms::client::ApplyGear(k.model, k.cls, k.look, worn);
                            if (k.root.Valid() && !k.seen) SetVisible(k.root, false); // (still waiting for where they are)
                        }
                    }
                    break;
                }
                Avatar a = MakeAvatar(id, name, cls, dressed, art, worn);
                a.level = level;
                if (id == m_myId) {
                    a.seen = true;
                    a.shownYaw = m_me.yaw;
                    SetAvatarPose(a, m_me.pos, m_me.yaw, 0.0f, 1.0f);
                }
                m_avatars[id] = std::move(a);
                break;
            }
            case Msg::PlayerLeft: {
                const std::uint16_t id = r.U16();
                if (auto it = m_avatars.find(id); it != m_avatars.end()) {
                    if (it->second.root.Valid()) m_world.DestroyEntity(it->second.root);
                    m_avatars.erase(it);
                }
                break;
            }
            case Msg::ChatOut: {
                const auto channel = realms::ChatChannel(std::min<std::uint8_t>(r.U8(), 4));
                r.U16();
                const std::string name = r.Str();
                const std::string text = r.Str();
                if (!r.Ok()) break;
                if (channel == realms::ChatChannel::Whisper) m_lastWhisper = name;
                AddChat(name, text, channel);
                break;
            }
            case Msg::PartyInvite: {
                const std::uint16_t from = r.U16();
                const std::string name = r.Str();
                if (!r.Ok()) break;
                m_invite = {from, name, m_clock};
                AddChat("", std::format("{} invites you to their party (Y to join, N to decline).", name));
                break;
            }
            case Msg::Party: {
                m_partyLeader = r.U16();
                const int n = r.U8();
                std::vector<PartyMember> members;
                for (int i = 0; i < n; ++i) {
                    PartyMember m;
                    m.id = r.U16();
                    m.name = r.Str();
                    m.cls = std::min<int>(r.U8(), int(CharacterClass::Count) - 1);
                    m.level = r.U8();
                    m.hp = r.I16();
                    m.maxHp = std::max<int>(1, r.I16());
                    m.pos.x = r.Pos();
                    m.pos.y = r.Pos();
                    m.realm = r.U8();
                    m.battle = r.U16();
                    members.push_back(m);
                }
                if (r.Ok()) m_party = std::move(members);
                break;
            }
            case Msg::Snapshot: OnSnapshot(r); break;
            case Msg::BattleStart: OnBattleStart(r); break;
            case Msg::BattleJoin: OnBattleJoin(r); break;
            case Msg::BattleEnd: OnBattleEnd(r); break;
            case Msg::BattleLeft: OnBattleLeft(r); break;
            case Msg::Progress: OnProgress(r); break;
            case Msg::Inventory: OnInventory(r); break;
            case Msg::Nodes: {
                const std::size_t n = r.U16();
                m_nodeGone.assign(m_zone.Nodes().size(), 0);
                for (std::size_t i = 0; i < n && r.Ok(); i += 8) {
                    const std::uint8_t bits = r.U8();
                    for (std::size_t b = 0; b < 8 && i + b < m_nodeGone.size(); ++b) m_nodeGone[i + b] = (bits >> b) & 1;
                }
                ShowNodes();
                break;
            }
            case Msg::NodeState: {
                const std::size_t node = r.U16();
                const bool there = r.U8() != 0;
                if (r.Ok() && node < m_nodeGone.size()) m_nodeGone[node] = !there, ShowNodes();
                break;
            }
            case Msg::RealmIs: {
                const auto realm = realms::Realm(std::min<std::uint8_t>(r.U8(), std::uint8_t(realms::Realm::Count) - 1));
                glm::vec2 at;
                at.x = r.F32();
                at.y = r.F32();
                const bool key = r.U8() != 0;
                if (!r.Ok()) break;
                if (key && !m_chestKey) AddChat("", std::format("You may open {}'s hoard, in the chamber beyond the hall.", realms::BossName(realms::Below(m_home))));
                m_chestKey = key;
                if (realm != m_realm || realm != m_realmWant) m_realmWant = realm, m_realmAt = at, m_realmPending = true;
                break;
            }
            case Msg::Where: {
                const auto place = realms::Place(std::min<std::uint8_t>(r.U8(), 3));
                if (r.Ok()) m_placeWant = place, m_placeFadeDir = 1;
                break;
            }
            case Msg::BattleState:
            case Msg::BattleTurn:
            case Msg::BattleMoved:
            case Msg::BattleHit:
            case Msg::BattleHeal:
            case Msg::BattleFace:
            case Msg::BattleSkill: OnBattleEvent(type, r); break;
            default: break;
        }
    }

    void OnSnapshot(realms::Reader& r) {
        const std::uint32_t tick = r.U32();
        const std::uint32_t ack = r.U32();
        glm::vec2 serverPos;
        serverPos.x = r.F32();
        serverPos.y = r.F32();
        const std::uint16_t battle = r.U16();
        const int n = r.U16();
        if (!r.Ok() || tick <= m_lastSnapshotTick) return; // late or duplicate
        m_lastSnapshotTick = tick;
        ++m_snapshots;

        // Keep our clock estimate close to the server's (it drifts with frame timing).
        const double diff = double(tick) - m_serverTick;
        m_serverTick = std::abs(diff) > 8.0 ? double(tick) : m_serverTick + diff * 0.1;

        // Reconciliation: start from where the server says we were after input `ack`,
        // then replay the inputs it hasn't processed yet. Any difference becomes a visual offset
        // that fades out, so corrections never look like teleports.
        m_myBattle = battle;
        m_me.locked = battle != 0 || m_placeWant != realms::Place::World; // in a bubble or indoors: the prediction stands still too
        const glm::vec2 before = m_me.pos;
        while (!m_pending.empty() && m_pending.front().seq <= ack) m_pending.pop_front();
        realms::MoveState s = m_me;
        s.pos = serverPos;
        for (const realms::MoveInput& in : m_pending) realms::StepMove(s, in, m_zone);
        m_me.pos = s.pos;
        m_correction += before - m_me.pos;
        if (glm::length(m_correction) > 4.0f) m_correction = glm::vec2(0.0f); // big jump: just snap
        m_lastCorrection = glm::length(before - m_me.pos);
        m_maxCorrection = std::max(m_maxCorrection, m_lastCorrection);

        std::vector<std::uint16_t> present;
        for (int i = 0; i < n; ++i) {
            const std::uint16_t id = r.U16();
            Sample smp;
            smp.tick = double(tick);
            smp.pos.x = r.Pos();
            smp.pos.y = r.Pos();
            smp.yaw = float(r.U8()) / 256.0f * glm::two_pi<float>();
            smp.speed = float(r.U8()) / 20.0f;
            if (!r.Ok()) break;
            present.push_back(id);
            auto it = m_avatars.find(id);
            if (it == m_avatars.end() || id == m_myId) continue;
            Avatar& a = it->second;
            if (!a.seen) {
                a.seen = true;
                a.shownYaw = smp.yaw;
                a.samples.clear();
            }
            a.samples.push_back(smp);
            while (a.samples.size() > 20) a.samples.pop_front();
        }
        // Players out of range: hide them until they come back.
        for (auto& [id, a] : m_avatars)
            if (id != m_myId) {
                const bool here = std::find(present.begin(), present.end(), id) != present.end();
                if (!here && a.seen) {
                    a.seen = false;
                    a.samples.clear();
                }
                if (a.root.Valid()) SetVisible(a.root, a.seen);
            }

        // Monsters near us.
        const int m = r.U16();
        for (int i = 0; i < m && r.Ok(); ++i) {
            const std::uint16_t id = r.U16();
            const std::uint8_t rawKind = r.U8();
            const auto kind = realms::MonsterKindOf(std::uint8_t(rawKind & 0x3F));
            Sample smp;
            smp.tick = double(tick);
            smp.pos.x = r.Pos();
            smp.pos.y = r.Pos();
            smp.yaw = float(r.U8()) / 256.0f * glm::two_pi<float>();
            smp.speed = float(r.U8()) / 20.0f;
            if (!r.Ok()) break;
            auto it = m_monsters.find(id);
            if (it == m_monsters.end()) {
                const int rank = (rawKind & realms::kBossBit) && (rawKind & realms::kEliteBit) ? 3 // (both: the world boss)
                               : (rawKind & realms::kBossBit) ? 2 : (rawKind & realms::kEliteBit) ? 1 : 0;
                it = m_monsters.emplace(id, MakeMonster(id, kind, rank)).first;
                it->second.shownYaw = smp.yaw;
            }
            MonsterView& mv = it->second;
            if (mv.dying >= 0.0f) continue;
            if (!mv.visible) {
                mv.samples.clear();
                mv.visible = true;
                if (mv.root.Valid()) SetVisible(mv.root, true);
            }
            mv.lastTick = tick;
            mv.samples.push_back(smp);
            while (mv.samples.size() > 20) mv.samples.pop_front();
        }
    }

    // ======================================================================================
    // Monsters
    // ======================================================================================
    MonsterView MakeMonster(std::uint16_t id, realms::MonsterKind kind, int rank) {
        MonsterView mv;
        mv.id = id;
        mv.kind = kind;
        mv.elite = rank != 0;
        mv.boss = rank >= 2;
        mv.root = m_world.CreateEntity(std::format("Monster{}", id));
        mv.model = realms::client::SpawnSkeleton(m_world, kind, mv.root, rank);
        return mv;
    }

    void UpdateMonsters(float dt) {
        const double renderTick = m_serverTick - 3.0;
        for (auto it = m_monsters.begin(); it != m_monsters.end();) {
            MonsterView& mv = it->second;
            if (mv.dying >= 0.0f) { // falls apart, then sinks away
                mv.dying += dt;
                if (mv.dying > 2.2f && mv.root.Valid()) mv.root.Local().position.y -= dt * 1.2f;
                if (mv.dying > 3.5f) {
                    if (mv.root.Valid()) m_world.DestroyEntity(mv.root);
                    it = m_monsters.erase(it);
                    continue;
                }
                ++it;
                continue;
            }
            const std::uint32_t missing = m_lastSnapshotTick - mv.lastTick;
            if (missing > 20 && mv.visible) { // out of range
                mv.visible = false;
                if (mv.root.Valid()) SetVisible(mv.root, false);
            }
            if (missing > 300) { // long gone (respawned with a new id, or far away)
                if (mv.root.Valid()) m_world.DestroyEntity(mv.root);
                it = m_monsters.erase(it);
                continue;
            }
            if (mv.visible && !mv.samples.empty() && mv.root.Valid()) {
                while (mv.samples.size() >= 2 && mv.samples[1].tick <= renderTick) mv.samples.pop_front();
                const Sample& s0 = mv.samples.front();
                glm::vec2 pos = s0.pos;
                float yaw = s0.yaw, speed = s0.speed;
                if (mv.samples.size() >= 2 && renderTick >= s0.tick) {
                    const Sample& s1 = mv.samples[1];
                    const float t = float(std::clamp((renderTick - s0.tick) / std::max(0.001, s1.tick - s0.tick), 0.0, 1.0));
                    pos = glm::mix(s0.pos, s1.pos, t);
                    yaw = s0.yaw + std::remainder(s1.yaw - s0.yaw, glm::two_pi<float>()) * t;
                    speed = glm::mix(s0.speed, s1.speed, t);
                }
                mv.root.Local().position = {pos.x, 0.0f, pos.y};
                mv.shownYaw += std::remainder(yaw - mv.shownYaw, glm::two_pi<float>()) * std::min(1.0f, dt * 12.0f);
                mv.root.Local().rotation = Yaw(mv.shownYaw);
                if (mv.model.Valid())
                    if (auto* anim = mv.model.TryGet<AnimatorComponent>()) anim->blendParameter = speed;
            }
            ++it;
        }
    }

    // ======================================================================================
    // Battle bubbles
    // ======================================================================================
    void OnBattleStart(realms::Reader& r) {
        BattleView b;
        b.id = r.U16();
        b.centre.x = r.F32();
        b.centre.y = r.F32();
        b.radius = r.F32();
        const int n = r.U8();
        for (int i = 0; i < n; ++i) {
            const std::uint8_t side = r.U8();
            const std::uint16_t id = r.U16();
            (side == 0 ? b.players : b.monsters).push_back(id);
        }
        if (!r.Ok() || m_battles.count(b.id)) return;
        b.field = realms::BattleField::Make(m_zone, b.centre, b.id); // the same arena the server made
        if (glm::distance(m_me.pos, b.centre) < kBuildRange) BuildDome(b); // far ones: built if we come closer
        const bool mine = std::find(b.players.begin(), b.players.end(), m_myId) != b.players.end();
        m_battles[b.id] = std::move(b);
        if (mine) EnterBattle(b.id);
        else if (glm::distance(m_me.pos, m_battles[b.id].centre) < 40.0f)
            Audio::PlayAt("assets/audio/battle_start.wav", glm::vec3(m_battles[b.id].centre.x, 1.0f, m_battles[b.id].centre.y), 0.6f);
    }

    void OnBattleJoin(realms::Reader& r) {
        const std::uint16_t id = r.U16();
        const std::uint8_t side = r.U8();
        const std::uint16_t who = r.U16();
        auto it = m_battles.find(id);
        if (!r.Ok() || it == m_battles.end()) return;
        (side == 0 ? it->second.players : it->second.monsters).push_back(who);
        if (side == 0 && who == m_myId) EnterBattle(id); // (the battle screen picks up newcomers as it mirrors)
        else if (side == 0 && m_myBattle == id) {
            const auto a = m_avatars.find(who);
            AddChat("", std::format("{} joined your battle!", a != m_avatars.end() ? a->second.name : std::string("Someone")));
        }
    }

    void OnBattleEnd(realms::Reader& r) {
        const std::uint16_t id = r.U16();
        const auto result = realms::BattleResult(r.U8());
        auto it = m_battles.find(id);
        if (!r.Ok() || it == m_battles.end()) return;
        BattleView& b = it->second;
        b.ending = 0.0f;
        if (result == realms::BattleResult::Won) {
            for (std::uint16_t mid : b.monsters) // the skeletons collapse...
                if (auto m = m_monsters.find(mid); m != m_monsters.end() && m->second.model.Valid()) {
                    m->second.dying = 0.0f;
                    if (auto* anim = m->second.model.TryGet<AnimatorComponent>()) {
                        anim->loop = false;
                        anim->Play("Death_A", 0.15f);
                    }
                }
            for (std::uint16_t pid : b.players) // ...and the winners cheer
                if (auto a = m_avatars.find(pid); a != m_avatars.end() && a->second.model.Valid())
                    if (auto* anim = a->second.model.TryGet<AnimatorComponent>()) {
                        anim->loop = false;
                        anim->Play("Cheer", 0.2f);
                        a->second.cheer = 2.4f;
                    }
        }
        const bool mine = std::find(b.players.begin(), b.players.end(), m_myId) != b.players.end();
        const bool won = result == realms::BattleResult::Won;
        if (mine && m_arena && m_arenaBattle == id) { // the battle screen plays the ending, then swirls back
            m_arena->Cheer(won ? realms::kHeroes : realms::kMonsters);
            m_arena->ClearMarks();
            m_arena->SetMusicVolume(0.0f);
            m_arenaExit = 3.4f;
        }
        if (mine) {
            m_inBattleUi = 0;
            m_bannerText = won ? "Victory!" : "Defeated";
            m_bannerTime = 0.0f;
            Audio::Play(won ? "assets/audio/victory.wav" : "assets/audio/defeat.wav", 0.7f);
            AddChat("", won ? "Victory! The skeletons crumble." : "Your party fell. You wake up by the well in Hearthmoor.");
            EMBER_INFO("Battle {} {} ({} turns seen; clicks {}, missed {})", id, won ? "won" : "lost", m_turnsSeen, m_picks, m_pickMisses);
        }
        if (m_fight.id == id) m_fight.id = 0; // (the screen keeps showing its last state until it closes)
    }

    // Someone escaped over the edge of a battle.
    void OnBattleLeft(realms::Reader& r) {
        const std::uint16_t id = r.U16(), who = r.U16();
        auto it = m_battles.find(id);
        if (!r.Ok() || it == m_battles.end()) return;
        std::erase(it->second.players, who);
        if (who == m_myId) {
            m_inBattleUi = 0;
            if (m_fight.id == id) m_fight.id = 0;
            if (m_arena && m_arenaBattle == id) {
                m_arena->ClearMarks();
                m_arena->SetMusicVolume(0.0f);
                m_arenaExit = 0.05f; // straight back to the world
            }
            AddChat("", "You slip over the edge of the battlefield and get away.");
            EMBER_INFO("Escaped battle {}", id);
        } else if (m_fight.id == id) {
            AddChat("", std::format("{} escaped the battle.", HeroName(who)));
        }
    }

    // Our gold, what we wear and what's in the bag (after joining, loot, or equipping / selling).
    void OnInventory(realms::Reader& r) {
        realms::Gear g;
        g.gold = r.U32();
        for (std::uint8_t& id : g.equipped) id = r.U8();
        const int n = r.U8();
        for (int i = 0; i < n; ++i) g.bag.push_back(r.U8());
        const int gold = r.U16(), found = r.U8();
        std::vector<std::uint8_t> items;
        for (int i = 0; i < found; ++i) items.push_back(r.U8());
        for (std::uint16_t& n : g.mats) n = r.U16();
        g.tools = r.U8();
        std::uint8_t got[int(realms::Mat::Count)];
        bool anyMats = false;
        for (std::uint8_t& n : got) n = r.U8(), anyMats |= n != 0;
        if (!r.Ok()) return;
        m_gear = g;
        if (!gold && items.empty() && !anyMats) return;
        m_newLoot |= !items.empty(); // a dot on the Inventory button until it's looked at
        m_loot.clear(); // shown on the victory screen, and kept in the chat
        m_lootTime = 0.0f;
        if (gold) m_loot.push_back({std::format("+{} gold", gold), IM_COL32(255, 215, 90, 255)});
        for (std::uint8_t id : items)
            if (const realms::ItemDef* item = realms::Item(id))
                m_loot.push_back({std::format("{}  ({})", item->name, realms::ItemBonuses(*item)),
                                  item->rarity == realms::Rarity::Rare ? IM_COL32(255, 170, 80, 255) : item->rarity == realms::Rarity::Uncommon ? IM_COL32(120, 200, 255, 255) : IM_COL32(235, 235, 235, 255)});
        for (int m = 0; m < int(realms::Mat::Count); ++m)
            if (got[m]) m_loot.push_back({std::format("+{} {}", got[m], realms::MatName(realms::Mat(m))), m == int(realms::Mat::Ember) ? IM_COL32(255, 150, 60, 255) : IM_COL32(190, 230, 170, 255)});
        for (const auto& line : m_loot) AddChat("", "Loot: " + line.text);
        if (!items.empty()) AddChat("", "Press I to see your gear.");
        EMBER_INFO("Loot: {} gold, {} items (bag {})", gold, items.size(), m_gear.bag.size());
    }

    void SendItem(realms::ItemAction action, std::size_t arg) {
        realms::Writer w(Msg::ItemAct);
        w.U8(std::uint8_t(action));
        w.U8(std::uint8_t(arg));
        Send(w, true);
    }

    // Our level, experience and stat points (after joining, a battle won, or a point spent).
    void OnProgress(realms::Reader& r) {
        realms::Progress p;
        p.level = r.U8();
        p.xp = r.U32();
        const std::uint32_t next = r.U32();
        p.points = r.U8();
        for (std::uint8_t& s : p.spent) s = r.U8();
        const int gained = r.U16(), levels = r.U8();
        const int hp = r.U16(), hpMax = r.U16(), potions = r.U8();
        for (std::uint8_t& a : p.ability) a = r.U8();
        p.asi = r.U8();
        if (!r.Ok()) return;
        if (p.xp < m_progress.xp && p.level == m_progress.level && !gained) m_xpLostAt = m_clock; // fell in battle: the bar flashes
        if (p.asi > m_progress.asi && p.level > m_progress.level)
            AddChat("", std::format("Ability Score Improvement! {} ability points to spend (press C).", p.asi));
        m_hp = hp, m_hpMax = std::max(1, hpMax), m_potions = potions;
        m_progress = p;
        m_xpNext = std::max<std::uint32_t>(1, next);
        if (gained) AddChat("", std::format("+{} experience.", gained));
        if (levels) { // announced once the victory has had its moment
            m_levelUpAt = m_clock + 4.2f;
            AddChat("", std::format("Level {}! You have {} stat point{} to spend (press C).", p.level, p.points, p.points == 1 ? "" : "s"));
            EMBER_INFO("Level {} ({} points)", p.level, p.points);
        }
    }

    // What happens in our battle (only its fighters are told).
    void OnBattleEvent(Msg type, realms::Reader& r) {
        realms::BattleEvent e;
        if (!realms::ParseBattleEvent(type, r, e)) return;
        if (type == Msg::BattleState && e.battle != m_fight.id) { // a battle we've just entered
            auto it = m_battles.find(e.battle);
            if (it == m_battles.end()) return;
            m_fight = {};
            m_fight.id = e.battle;
            m_fight.field = it->second.field;
            m_turnsSeen = 0;
        }
        if (e.battle != m_fight.id) return;
        const bool wasMine = m_fight.MyTurn(m_myId);
        m_fight.Apply(e);
        if (type == Msg::BattleTurn) {
            ++m_turnsSeen;
            m_facing = false;
            if (m_fight.MyTurn(m_myId) && !wasMine) {
                ++m_myTurns;
                m_skillAim = -1;
                Audio::Play("assets/audio/your_turn.wav", 0.6f);
                m_turnFlash = 0.0f;
            }
        }
        if (type == Msg::BattleSkill) { // a class ability: its name, over whoever used it, for a moment
            if (const realms::BattleUnit* u = [&]() -> const realms::BattleUnit* {
                    const int k = realms::rules::Find(m_fight.units, e.unit.side, e.unit.id);
                    return k >= 0 ? &m_fight.units[std::size_t(k)] : nullptr;
                }())
                m_callout = {realms::ClassSkill(realms::CharacterClass(u->kind), e.slot).name, u->Tile(), 0.0f};
            if (e.unit.side == realms::kHeroes && e.unit.id == m_myId) Audio::Play("assets/audio/victory.wav", 0.25f, 1.6f);
            return;
        }
        if (!m_arena || m_arenaBattle != e.battle) return; // (the screen catches up when it opens)
        switch (type) {
            case Msg::BattleState: m_arena->Sync(m_fight.units, [this](std::uint16_t id) { return HeroName(id); }); break;
            case Msg::BattleTurn: m_arena->SetTurn(e.unit); break;
            case Msg::BattleMoved: m_arena->OnMoved(e.unit, e.path, e.facing); break;
            case Msg::BattleHit: m_arena->OnHit(e.unit, e.target, e.amount, e.hp, e.flags, e.facing, e.natural, e.total); break;
            case Msg::BattleHeal: m_arena->OnHeal(e.unit, e.amount, e.hp); break;
            case Msg::BattleFace: m_arena->OnFace(e.unit, e.facing); break;
            default: break;
        }
    }

    std::string HeroName(std::uint16_t id) const {
        const auto a = m_avatars.find(id);
        return a != m_avatars.end() ? a->second.name : std::string("Hero");
    }
    std::string UnitName(realms::UnitKey key) const {
        if (key.side == realms::kHeroes) return HeroName(key.id);
        const int k = realms::rules::Find(m_fight.units, key.side, key.id);
        std::string name = k >= 0 ? realms::MonsterName(realms::MonsterKind(m_fight.units[std::size_t(k)].kind)) : "Skeleton";
        return name.rfind("Skeleton ", 0) == 0 ? name.substr(9) : name;
    }

    void EnterBattle(std::uint16_t id) {
        m_inBattleUi = id;
        { // face the skeletons (the server turns us too; this keeps the prediction in step)
            glm::vec2 foes(0.0f);
            int n = 0;
            for (std::uint16_t mid : m_battles[id].monsters)
                if (auto m = m_monsters.find(mid); m != m_monsters.end() && !m->second.samples.empty()) foes += m->second.samples.back().pos, ++n;
            if (n) {
                const glm::vec2 d = foes / float(n) - m_me.pos;
                if (glm::length(d) > 0.01f) m_me.yaw = std::atan2(-d.x, -d.y);
            }
        }
        Audio::Play("assets/audio/battle_start.wav", 0.8f);
        StartSwirl(id); // into the battle screen
        const BattleView& b = m_battles[id];
        AddChat("", std::format("A battle! {} skeleton{} block{} the way.", b.monsters.size(), b.monsters.size() == 1 ? "" : "s",
                                b.monsters.size() == 1 ? "s" : ""));
        EMBER_INFO("Entered battle {} ({} players, {} monsters)", id, b.players.size(), b.monsters.size());
        if (m_shotOnBattle && !m_shotTaken) m_shotAt = m_clock + (m_shotSwirl ? 0.45f : m_shotBattleDelay);
    }

    // The bubble as the open world sees it: a low dome of glowing ribs over the frozen fighters, a
    // curtain of light rising round its edge. (The fight itself is on the battle screen.)
    void BuildDome(BattleView& b) {
        if (!m_dotMesh) {
            m_dotMesh = std::shared_ptr<Mesh>(Mesh::Sphere(1.0f, 10, 6).release());
            m_dotMat = Material::CreateLit("BubbleDot");
            m_dotMat->Set("u_BaseColor", glm::vec4(0.2f, 0.15f, 0.05f, 1.0f));
            m_dotMat->Set("u_Emissive", glm::vec3(1.5f, 0.95f, 0.3f));
        }
        b.root = m_world.CreateEntity("Bubble");
        b.root.Local().position = {b.centre.x, 0.0f, b.centre.y};
        b.cage = m_world.CreateEntity("Cage", b.root);
        b.cage.Local().scale = glm::vec3(0.01f);
        auto dot = [&](glm::vec3 pos, float size) {
            Entity e = m_world.CreateEntity("Dot", b.cage);
            e.Local().position = pos;
            e.Local().scale = glm::vec3(size);
            e.Add<MeshRendererComponent>(MeshRendererComponent{m_dotMesh, m_dotMat, true});
        };
        const glm::vec3 shape(b.radius, b.radius * 0.5f, b.radius);
        for (int a = 0; a < 18; ++a) {
            const float az = float(a) / 18.0f * glm::two_pi<float>();
            for (int k = 0; k <= 7; ++k) {
                const float el = float(k) / 8.0f * glm::half_pi<float>();
                dot(glm::vec3(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az)) * shape, k == 0 ? 0.14f : 0.09f);
            }
        }
        dot({0.0f, shape.y, 0.0f}, 0.16f);
        for (int i = 0; i < 28; ++i) {
            const float a = float(i) / 28.0f * glm::two_pi<float>();
            Entity e = m_world.CreateEntity("BubbleLight", b.root);
            e.Local().position = {std::cos(a) * b.radius, 0.3f, std::sin(a) * b.radius};
            auto f = ParticlePreset("Magic");
            f.rate = 7.0f;
            f.maxParticles = 30;
            f.spawnRadius = 0.8f;
            f.velocity = {0.0f, 1.3f, 0.0f};
            f.spread = 0.1f;
            f.gravity = {0.0f, 0.2f, 0.0f};
            f.lifetimeMin = 1.0f;
            f.lifetimeMax = 1.8f;
            f.sizeStart = 0.07f;
            f.colorStart = {1.0f, 0.8f, 0.35f, 1.0f};
            f.colorEnd = {1.0f, 0.45f, 0.1f, 0.0f};
            f.intensity = 1.8f;
            f.emitting = false;
            e.Add<ParticleEmitterComponent>(f);
        }
        Entity glow = m_world.CreateEntity("BubbleGlow", b.root);
        glow.Local().position = {0.0f, 3.0f, 0.0f};
        LightComponent light{LightComponent::Type::Point, {1.0f, 0.75f, 0.45f}, 5.0f};
        light.range = b.radius * 1.6f;
        glow.Add<LightComponent>(light);
    }

    void UpdateBattles(float dt) {
        for (auto it = m_battles.begin(); it != m_battles.end();) {
            BattleView& b = it->second;
            b.age += dt;
            b.timeLeft = std::max(0.0f, b.timeLeft - dt);
            if (b.ending >= 0.0f) b.ending += dt;
            if (!b.root.Valid() && b.ending < 0.0f && glm::distance(ListenerPos(), b.centre) < kBuildRange) BuildDome(b);
            float cage = std::clamp(b.age / 0.6f, 0.0f, 1.0f);
            if (b.ending >= 0.0f) cage *= std::max(0.0f, 1.0f - b.ending / 0.5f);
            if (b.cage.Valid()) b.cage.Local().scale = glm::vec3(std::max(0.01f, cage * cage * (3.0f - 2.0f * cage)));
            if (b.root.Valid())
                for (Entity c : b.root.Children()) // particles ignore scale: switch the curtain on and off instead
                    if (auto* em = c.TryGet<ParticleEmitterComponent>()) em->emitting = b.ending < 0.0f && b.age > 0.4f;
            if (b.ending > 0.6f) {
                if (b.root.Valid()) m_world.DestroyEntity(b.root);
                it = m_battles.erase(it);
                continue;
            }
            ++it;
        }
    }

    // ======================================================================================
    // The battle screen: a swirl in, the arena while the fight lasts, a swirl back out.
    // ======================================================================================
    void StartSwirl(std::uint16_t battle) {
        m_swirlBattle = battle; // 0: back to the world
        m_swirlDir = 1;
    }

    void UpdateSwirl(float dt) {
        if (m_swirlDir == 0) return;
        m_swirl += float(m_swirlDir) * dt / kSwirlSeconds;
        if (m_swirlDir > 0 && m_swirl >= 1.0f) { // the screen is covered: swap what's behind it
            m_swirl = 1.0f;
            if (m_swirlBattle) OpenArena(m_swirlBattle);
            else CloseArena();
            m_swirlDir = -1;
        } else if (m_swirlDir < 0 && m_swirl <= 0.0f) {
            m_swirl = 0.0f;
            m_swirlDir = 0;
        }
    }

    void OpenArena(std::uint16_t id) {
        auto it = m_battles.find(id);
        if (it == m_battles.end() || it->second.ending >= 0.0f) return; // over before we got there
        const BattleView& b = it->second;
        m_arena = std::make_unique<BattleArena>(m_zone, b.field, id);
        m_arena->heroLook = [this](std::uint16_t pid) {
            auto who = m_avatars.find(pid);
            return who != m_avatars.end() ? who->second.look : realms::Look(0);
        };
        m_arena->heroWorn = [this](std::uint16_t pid) -> realms::client::Worn {
            auto who = m_avatars.find(pid);
            return who != m_avatars.end() ? who->second.worn : realms::client::Worn{};
        };
        m_arena->heroMask = [this](std::uint16_t pid) -> const realms::MaskArt* {
            auto who = m_avatars.find(pid);
            return who != m_avatars.end() ? &who->second.mask : nullptr;
        };
        m_arenaBattle = id;
        m_arenaExit = -1.0f;
        m_arena->ViewFrom(m_me.pos - b.centre); // look from our side
        if (m_fight.id == id) {
            m_arena->Sync(m_fight.units, [this](std::uint16_t pid) { return HeroName(pid); });
            if (m_fight.hasTurn) m_arena->SetTurn(m_fight.turn);
        }
        m_bannerText = "Battle!";
        m_bannerTime = 0.0f;
        EMBER_INFO("Battle screen: {} arena", realms::client::ThemeName(m_arena->Theme()));
    }

    void CloseArena() {
        m_arena.reset();
        m_arenaBattle = 0;
        m_arenaExit = -1.0f;
    }

    // Our turn: marks on the tiles we can reach and the enemies we can strike; clicks become orders.
    void UpdateBattleInput(float dt) {
        m_arena->ClearMarks();
        m_hoverInfo.clear();
        m_fight.turnLeft = std::max(0.0f, m_fight.turnLeft - dt);
        m_actCooldown -= dt;
        m_turnFlash += dt;
        if (m_fight.id != m_arenaBattle || m_arenaExit >= 0.0f || m_swirlDir != 0) return;
        if (m_autopilot && !m_pickTest) { // test mode: fights by itself
            if (auto act = m_auto.Think(m_fight, m_myId, dt)) Send(*act, true);
            return;
        }
        if (!m_fight.MyTurn(m_myId) || m_arena->Busy() || m_actCooldown > 0.0f) return;
        const int self = m_fight.Self(m_myId);
        if (self < 0 || !m_fight.units[std::size_t(self)].alive) return;
        namespace rules = realms::rules;
        const realms::BattleUnit& me = m_fight.units[std::size_t(self)];
        const bool canMove = !m_fight.moved, canAct = !m_fight.acted;
        rules::Reach reach{};
        if (canMove) {
            reach = rules::Reachable(m_fight.field, m_fight.units, self);
            for (int t = 0; t < rules::kTiles; ++t)
                if (reach.steps[std::size_t(t)] > 0) // (green: the rim of the field, where you can escape)
                    m_arena->MarkTile(t, rules::IsRim(m_fight.field, t % realms::BattleField::kSize, t / realms::BattleField::kSize) ? BattleArena::Mark::Exit
                                                                                                                                  : BattleArena::Mark::Move);
        }
        if (canAct)
            for (const realms::BattleUnit& u : m_fight.units)
                if (rules::CanAttack(m_fight.field, me, me.i, me.j, u)) m_arena->MarkTile(u.Tile(), BattleArena::Mark::Attack);
        const auto order = [&](const realms::Writer& w) {
            Send(w, true);
            m_actCooldown = 0.4f;
            m_pickWait = 0.0f;
        };
        const ImGuiIO& io = ImGui::GetIO();
        const glm::vec2 screenSize(io.DisplaySize.x, io.DisplaySize.y);
        glm::vec2 mouse = Input::MousePosition();
        bool click = Input::WasMousePressed(MouseButton::Left), free = !io.WantCaptureMouse;
        if (m_pickTest) { // test mode: plays through the same clicks a person would make
            m_pickWait += dt;
            if (m_shotOnTurn && !m_shotTaken && m_myTurns >= 2 && canMove && canAct && m_pickWait > 0.7f && m_shotAt <= 0.0f) m_shotAt = m_clock;
            rules::Plan plan = rules::Choose(m_fight.field, m_fight.units, self, canMove, canAct);
            if (m_escapeTest) { // run for the rim of the field and escape
                plan = {};
                if (rules::IsRim(m_fight.field, me.i, me.j)) {
                    if (m_pickWait > 1.0f) order(realms::wire::Act(realms::BattleAction::Escape));
                    return;
                }
                float furthest = glm::length(glm::vec2(float(me.i) - realms::BattleField::kHalf, float(me.j) - realms::BattleField::kHalf));
                for (int t = 0; canMove && t < rules::kTiles; ++t) {
                    const float d = glm::length(glm::vec2(float(t % realms::BattleField::kSize) - realms::BattleField::kHalf, float(t / realms::BattleField::kSize) - realms::BattleField::kHalf));
                    if (reach.steps[std::size_t(t)] > 0 && d > furthest) furthest = d, plan.moveTile = t;
                }
            }
            if (canAct && plan.target >= 0 && plan.moveTile < 0 && m_skillAim < 0 && m_pickWait > 0.9f) // an ability, through its button, when one fits
                for (int slot = 0; slot < realms::kSkillSlots; ++slot)
                    if (realms::SkillUnlocked(me, slot) && !me.cool[std::size_t(slot)] && realms::ClassSkill(realms::CharacterClass(me.kind), slot).aim == realms::SkillAim::Enemy &&
                        rules::SkillValid(m_fight.field, m_fight.units, self, slot, plan.target)) {
                        m_wantSkill = slot;
                        EMBER_INFO("Pick test: ability {}", realms::ClassSkill(realms::CharacterClass(me.kind), slot).name);
                        break;
                    }
            const int want = plan.moveTile >= 0 ? plan.moveTile : plan.target >= 0 ? m_fight.units[std::size_t(plan.target)].Tile() : -1;
            free = true;
            click = false;
            if (plan.potion) m_wantPotion = m_pickWait > 1.3f;
            else if (want < 0) m_wantEndTurn = m_pickWait > 1.3f;
            else {
                mouse = m_arena->ScreenOf(want, screenSize, plan.moveTile < 0 ? 1.0f : 0.0f); // a fighter: aim at the body
                click = m_pickWait > 1.3f;
                if (click) {
                    const int got = m_arena->PickTile(mouse, screenSize);
                    ++m_picks;
                    if (got != want) ++m_pickMisses, EMBER_WARN("Pick test: wanted tile {}, the cursor found {}", want, got);
                }
                if (m_pickWait > 3.0f) m_wantEndTurn = true; // something was in the way
            }
        }
        const bool onRim = rules::IsRim(m_fight.field, me.i, me.j);
        if (!canMove && !canAct) m_facing = true; // nothing left to do but choose which way to face
        if (m_facing) { // the turn ends by picking a facing: towards the cursor, or automatically
            m_arena->ClearMarks();
            static const int fi[] = {1, 0, -1, 0}, fj[] = {0, 1, 0, -1};
            int facing = me.facing;
            const int hover = free ? m_arena->PickTile(mouse, screenSize) : -1;
            if (hover >= 0 && hover != me.Tile())
                facing = realms::FacingToward(hover % realms::BattleField::kSize - me.i, hover / realms::BattleField::kSize - me.j);
            for (int f = 0; f < 4; ++f)
                if (m_fight.field.IsFloor(me.i + fi[f], me.j + fj[f]))
                    m_arena->MarkTile(realms::BattleField::Index(me.i + fi[f], me.j + fj[f]), f == facing ? BattleArena::Mark::Path : BattleArena::Mark::Move);
            m_arena->OnFace({me.side, me.id}, facing); // turn to show it
            m_hoverInfo = "Which way to face? Point and click. Your back and sides are weak spots.";
            if (free && click && hover >= 0) order(realms::wire::Act(realms::BattleAction::EndTurn, facing)), m_facing = false;
            else if (!io.WantTextInput && (Input::WasKeyPressed(SDL_SCANCODE_SPACE) || m_wantEndTurn))
                order(realms::wire::Act(realms::BattleAction::EndTurn, realms::kAutoFacing)), m_facing = false;
            else if ((canMove || canAct) && Input::WasMousePressed(MouseButton::Right)) {
                m_facing = false; // changed our mind
                m_arena->OnFace({me.side, me.id}, me.facing);
            }
            m_wantEndTurn = m_wantPotion = m_wantEscape = false;
            return;
        }
        // A class ability: 1 2 3 (or its button). One that needs a target waits for a click on it; right-click cancels.
        if (!io.WantTextInput && canAct) {
            static const SDL_Scancode keys[] = {SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3};
            for (int slot = 0; slot < realms::kSkillSlots; ++slot)
                if (Input::WasKeyPressed(keys[slot])) m_wantSkill = slot;
        }
        if (m_wantSkill >= 0) {
            const int slot = m_wantSkill;
            m_wantSkill = -1;
            if (canAct && realms::SkillUnlocked(me, slot) && !me.cool[std::size_t(slot)]) {
                const realms::SkillDef& sk = realms::ClassSkill(realms::CharacterClass(me.kind), slot);
                if (sk.aim == realms::SkillAim::Self) {
                    if (rules::SkillValid(m_fight.field, m_fight.units, self, slot, self)) order(realms::wire::Act(realms::BattleAction::Skill, slot, 0, {me.side, me.id}));
                    else AddChat("", std::format("{}: there's nobody close enough.", sk.name));
                } else {
                    m_skillAim = m_skillAim == slot ? -1 : slot; // (pressed again: put it away)
                }
            }
        }
        if (!canAct) m_skillAim = -1;
        if (m_skillAim >= 0) {
            const realms::SkillDef& sk = realms::ClassSkill(realms::CharacterClass(me.kind), m_skillAim);
            m_arena->ClearMarks();
            for (int u = 0; u < int(m_fight.units.size()); ++u)
                if (rules::SkillValid(m_fight.field, m_fight.units, self, m_skillAim, u))
                    m_arena->MarkTile(m_fight.units[std::size_t(u)].Tile(), sk.aim == realms::SkillAim::Ally ? BattleArena::Mark::Path : BattleArena::Mark::Attack);
            m_hoverInfo = std::format("{}: click {}. Right-click to cancel.", sk.name, sk.aim == realms::SkillAim::Ally ? "a hero to heal (green)" : "a marked enemy");
            const int hover = free ? m_arena->PickTile(mouse, screenSize) : -1;
            const int target = hover >= 0 ? rules::UnitAt(m_fight.units, hover) : -1;
            if (target >= 0 && rules::SkillValid(m_fight.field, m_fight.units, self, m_skillAim, target)) {
                const realms::BattleUnit& t = m_fight.units[std::size_t(target)];
                if (sk.effect == realms::SkillEffect::Heal) {
                    m_hoverInfo = std::format("{} on {}: +{} health", sk.name, UnitName({t.side, t.id}),
                                              std::min<int>(int(std::lround(float(t.maxHp) * sk.power)), t.maxHp - t.hp));
                } else {
                    const rules::Hit hit = rules::SkillDamage(m_fight.field, me, t, sk);
                    rules::Odds odds = rules::AttackOdds(m_fight.field, me, me.i, me.j, t);
                    odds.advantage |= sk.advantage;
                    const auto also = rules::SkillAlsoHits(m_fight.units, self, target, sk);
                    m_hoverInfo = std::format("{} on {}: {}% to hit, {} damage{}{}", sk.name, UnitName({t.side, t.id}), int(std::lround(rules::HitChance(odds) * 100.0f)),
                                              hit.damage, also.empty() ? std::string() : std::format(" (+{} more hit)", also.size()),
                                              (hit.flags & realms::kHitKill) ? " - finishes it" : "");
                    for (int a : also) m_arena->MarkTile(m_fight.units[std::size_t(a)].Tile(), BattleArena::Mark::Path);
                }
                if (click) order(realms::wire::Act(realms::BattleAction::Skill, m_skillAim, 0, {t.side, t.id})), m_skillAim = -1;
            }
            if (Input::WasMousePressed(MouseButton::Right) || (!io.WantTextInput && Input::WasKeyPressed(SDL_SCANCODE_ESCAPE))) m_skillAim = -1, m_escUsed = true;
            m_wantEndTurn = m_wantPotion = m_wantEscape = false;
            return;
        }
        if (free) {
            const int hover = m_arena->PickTile(mouse, screenSize);
            const int target = hover >= 0 ? rules::UnitAt(m_fight.units, hover) : -1;
            if (canAct && target >= 0 && rules::CanAttack(m_fight.field, me, me.i, me.j, m_fight.units[std::size_t(target)])) {
                const realms::BattleUnit& t = m_fight.units[std::size_t(target)];
                const rules::Hit hit = rules::Damage(m_fight.field, me, me.i, me.j, t);
                const rules::Odds odds = rules::AttackOdds(m_fight.field, me, me.i, me.j, t);
                const int need = std::clamp(odds.ac - odds.bonus, 2, 20);
                m_hoverInfo = std::format("Attack {}: {}% to hit (d20{:+} vs AC {}{}), {} damage{}{}{}", UnitName({t.side, t.id}),
                                          int(std::lround(rules::HitChance(odds) * 100.0f)), odds.bonus, odds.ac, odds.advantage ? ", roll twice" : "", hit.damage,
                                          (hit.flags & realms::kHitBack) ? " (from behind)" : (hit.flags & realms::kHitSide) ? " (from the side)" : "",
                                          (hit.flags & realms::kHitHigh) ? " (higher ground)" : "", (hit.flags & realms::kHitKill) ? " - finishes it" : "");
                (void)need;
                if (click) order(realms::wire::Act(realms::BattleAction::Attack, 0, 0, {t.side, t.id}));
            } else if (canMove && hover >= 0 && reach.steps[std::size_t(hover)] > 0) {
                const std::vector<int> path = rules::PathTo(reach, hover);
                for (int t : path) m_arena->MarkTile(t, BattleArena::Mark::Path);
                m_hoverInfo = std::format("Move {} tile{}{}", reach.steps[std::size_t(hover)], reach.steps[std::size_t(hover)] == 1 ? "" : "s",
                                          rules::IsRim(m_fight.field, hover % realms::BattleField::kSize, hover / realms::BattleField::kSize)
                                              ? " - the edge of the field: you can escape from there" : "");
                const auto provokes = rules::PathProvokes(m_fight.field, m_fight.units, self, path);
                if (!provokes.empty()) { // stepping out of an enemy's face
                    std::string who;
                    for (const rules::Provoke& pv : provokes) {
                        const realms::BattleUnit& e = m_fight.units[std::size_t(pv.unit)];
                        who += (who.empty() ? "" : ", ") + UnitName({e.side, e.id});
                        m_arena->MarkTile(e.Tile(), BattleArena::Mark::Attack);
                    }
                    m_hoverInfo += std::format("  -  WARNING: provokes {} opportunity attack{} ({})", provokes.size(), provokes.size() == 1 ? "" : "s", who);
                }
                if (click) order(realms::wire::Act(realms::BattleAction::Move, hover % realms::BattleField::kSize, hover / realms::BattleField::kSize));
            } else if (target >= 0 && target != self) {
                const realms::BattleUnit& t = m_fight.units[std::size_t(target)];
                m_hoverInfo = std::format("{}  {}/{} HP", UnitName({t.side, t.id}), t.hp, t.maxHp);
                if (canAct && rules::InReach(m_fight.field, me, me.i, me.j, t)) // close enough, but something is in the way
                    m_hoverInfo += me.Stats().magic ? "  -  no clear line for a spell (something is in the way)" : "  -  no clear shot (something is in the way)";
            }
        }
        if (!io.WantTextInput) {
            if (Input::WasKeyPressed(SDL_SCANCODE_SPACE) || m_wantEndTurn) {
                if (m_pickTest) order(realms::wire::Act(realms::BattleAction::EndTurn, rules::FaceNearestEnemy(m_fight.units, self)));
                else m_facing = true; // next: which way to face
            } else if (onRim && (Input::WasKeyPressed(SDL_SCANCODE_R) || m_wantEscape)) order(realms::wire::Act(realms::BattleAction::Escape));
            else if ((Input::WasKeyPressed(SDL_SCANCODE_F) || m_wantPotion) && canAct && me.potions > 0 && me.hp < me.maxHp)
                order(realms::wire::Act(realms::BattleAction::Potion));
        }
        m_wantEndTurn = m_wantPotion = m_wantEscape = false;
    }

    void UpdateArena(float dt) {
        if (!m_arena) return;
        if (m_arenaExit >= 0.0f && (m_arenaExit -= dt) <= 0.0f && m_swirlDir == 0) StartSwirl(0);
        UpdateBattleInput(dt);
        m_arena->Update(dt, m_swirlDir == 0 && !ImGui::GetIO().WantTextInput);
    }

    // The swirl: dark blades sweep round from the edges until the screen is covered, then open again.
    void DrawSwirl() {
        if (m_swirl <= 0.0f) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const ImVec2 c(screen.x * 0.5f, screen.y * 0.5f);
        const float R = std::sqrt(screen.x * screen.x + screen.y * screen.y) * 0.6f;
        const float t = m_swirl * m_swirl * (3.0f - 2.0f * m_swirl);
        const float spin = m_clock * 3.0f + (1.0f - t) * 2.0f;
        constexpr int kBlades = 12;
        for (int i = 0; i < kBlades; ++i) {
            const float a0 = float(i) / kBlades * glm::two_pi<float>() + spin;
            const float width = t * glm::two_pi<float>() / kBlades * 1.02f;
            ImVec2 pts[10];
            int n = 0;
            pts[n++] = c;
            for (int k = 0; k <= 8; ++k) { // the blade's outer edge curls like a spiral
                const float f = float(k) / 8.0f;
                const float a = a0 + width * f + (1.0f - f) * 0.4f * (1.0f - t);
                pts[n++] = ImVec2(c.x + std::cos(a) * R, c.y + std::sin(a) * R);
            }
            dl->AddConvexPolyFilled(pts, n, IM_COL32(18, 12, 30, 255));
            dl->AddLine(c, pts[1], IM_COL32(255, 190, 90, int(200 * (1.0f - t * 0.6f))), 3.0f);
        }
        if (t > 0.92f) dl->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(18, 12, 30, int(255 * (t - 0.92f) / 0.08f)));
    }

    void SetVisible(Entity e, bool visible) {
        if (auto* mr = e.TryGet<MeshRendererComponent>()) {
            // only toggle parts that aren't hidden on purpose (weapons of other loadouts)
            if (!e.Has<HiddenPart>()) mr->visible = visible;
        }
        for (Entity c : e.Children()) SetVisible(c, visible);
    }

    void SendInput() {
        realms::MoveInput in;
        in.seq = ++m_seq;
        glm::vec2 dir(0.0f);
        const bool typing = ImGui::GetIO().WantTextInput;
        if (!typing) {
            // Screen-relative: with the view unturned the camera looks north (-Z), so up on the keyboard is -Z.
            if (Input::IsKeyDown(SDL_SCANCODE_W) || Input::IsKeyDown(SDL_SCANCODE_UP)) dir.y -= 1.0f;
            if (Input::IsKeyDown(SDL_SCANCODE_S) || Input::IsKeyDown(SDL_SCANCODE_DOWN)) dir.y += 1.0f;
            if (Input::IsKeyDown(SDL_SCANCODE_A) || Input::IsKeyDown(SDL_SCANCODE_LEFT)) dir.x -= 1.0f;
            if (Input::IsKeyDown(SDL_SCANCODE_D) || Input::IsKeyDown(SDL_SCANCODE_RIGHT)) dir.x += 1.0f;
            if (Input::IsKeyDown(SDL_SCANCODE_LSHIFT) || Input::IsKeyDown(SDL_SCANCODE_RSHIFT)) in.flags |= realms::kRun;
        }
        if (glm::dot(dir, dir) > 0.0f) { // the keys follow the screen, whichever way the view is turned
            const float c = std::cos(m_viewYaw), s = std::sin(m_viewYaw);
            dir = glm::vec2(c * dir.x + s * dir.y, -s * dir.x + c * dir.y);
        }
        if (m_autopilot) {
            AutopilotDir(dir, in.flags);
            // (test: walked into something - a well, a wall - step round it for a moment)
            const bool trying = glm::dot(dir, dir) > 0.01f && !m_me.locked;
            m_autoStuck = trying && glm::distance(m_me.pos, m_mePrev) < 0.01f ? m_autoStuck + realms::kTickDt : 0.0f;
            if (m_autoStuck > 0.5f) m_autoSidestep = 1.0f, m_autoStuck = 0.0f, m_autoSide = -m_autoSide;
            if (m_autoSidestep > 0.0f && trying) {
                m_autoSidestep -= realms::kTickDt;
                dir = glm::vec2(-dir.y, dir.x) * m_autoSide + dir * 0.3f;
            }
        }
        if (m_walkSouth) dir = {0.0f, 1.0f};
        if (m_arena || m_swirl > 0.0f) dir = glm::vec2(0.0f); // on the battle screen: the keys aren't for walking
        if (glm::dot(dir, dir) > 0.0f) dir = glm::normalize(dir);
        in.dx = std::int8_t(std::lround(dir.x * 127.0f));
        in.dz = std::int8_t(std::lround(dir.y * 127.0f));

        m_mePrev = m_me.pos; // (drawn between the last two steps, so 30 steps a second look smooth)
        realms::StepMove(m_me, in, m_zone); // predict: move now, the server confirms later
        if (glm::distance(m_mePrev, m_me.pos) > 3.0f) m_mePrev = m_me.pos; // moved by the server (a battle, town): no glide
        m_pending.push_back(in);
        while (m_pending.size() > 90) m_pending.pop_front();

        realms::Writer w(Msg::Input);
        const int count = std::min<int>(3, int(m_pending.size()));
        w.U8(std::uint8_t(count));
        for (int i = 0; i < count; ++i) { // newest first; the last three in every packet
            const auto& p = m_pending[m_pending.size() - 1 - std::size_t(i)];
            w.U32(p.seq);
            w.I8(p.dx);
            w.I8(p.dz);
            w.U8(p.flags);
        }
        Send(w, false);
    }

    void AutopilotDir(glm::vec2& dir, std::uint8_t& flags) { // test mode: a tour of every area
        if (std::getenv("REALMS_AUTO_DEBUG") && (m_seq % 60) == 0)
            EMBER_INFO("autopilot: at ({:.0f},{:.0f}) locked {} hunt {} boss phase {} at ({:.0f},{:.0f}) realm {} home {}", m_me.pos.x, m_me.pos.y, m_me.locked, m_hunt, m_wb.phase,
                       m_wb.pos.x, m_wb.pos.y, int(m_realm), int(m_home));
        if (m_hunt && !m_me.locked && !(m_questTest && QuestsWaiting(true)) && !(m_cryptTest && (realms::IsSurface(m_realm) || m_chestKey || m_cryptDone))) { // or: go and pick a fight with the nearest skeleton
            if (m_wb.phase == 2 && m_realm == m_home && glm::distance(m_wb.pos, m_me.pos) > 14.0f) { // (a world boss up: to it first)
                const auto walkable = [&](realms::HexCoord h) { // (the hex itself, or a walkable neighbour: the well's square isn't)
                    for (int d = -1; d < 6 && !m_zone.Walkable(h); ++d)
                        if (d >= 0 && m_zone.Walkable(realms::Zone::Neighbor(h, d))) return realms::Zone::Neighbor(h, d);
                    return h;
                };
                const auto path = m_zone.FindPath(walkable(m_zone.HexAt(m_me.pos)), walkable(m_zone.HexAt(m_wb.pos)));
                dir = (path.size() > 2 ? m_zone.WalkPoint(path[1]) : m_wb.pos) - m_me.pos;
                flags = 0;
                return;
            }
            const MonsterView* best = nullptr;
            float bestD = 60.0f;
            for (const auto& [id, mv] : m_monsters)
                if (mv.visible && mv.dying < 0.0f && mv.root.Valid()) {
                    const glm::vec3 p = mv.root.Local().position;
                    const float d = glm::distance(glm::vec2(p.x, p.z), m_me.pos);
                    if (d < bestD) bestD = d, best = &mv;
                }
            if (best) {
                const glm::vec3 p = best->root.Local().position;
                dir = glm::vec2(p.x, p.z) - m_me.pos;
                flags = 0;
                return;
            }
        }
        if (m_travelTest && !m_me.locked && m_travelHops < 1 && m_realm == m_home) { // or: to the road out
            const glm::vec2 goal = m_zone.Ways().back().pos; // (the valley: to the Darkwood; the Darkwood: on to the Sunscar)
            const auto path = m_zone.FindPath(m_zone.HexAt(m_me.pos), m_zone.HexAt(goal));
            dir = (path.size() > 2 ? m_zone.WalkPoint(path[1]) : goal) - m_me.pos;
            if (glm::length(dir) < 0.6f) dir = glm::vec2(0.0f);
            flags = realms::kRun;
            return;
        }
        if (m_questTest && m_talking) { // test: stand still while talking
            dir = glm::vec2(0.0f);
            flags = 0;
            return;
        }
        if (m_questTest && (m_questTalks < 1 || QuestsWaiting(true)) && !m_talking && !m_me.locked && realms::IsSurface(m_realm)) { // test: to the quest-giver
            const glm::vec2 goal = m_zone.Giver();
            const auto path = m_zone.FindPath(m_zone.HexAt(m_me.pos), m_zone.HexAt(goal));
            dir = (path.size() > 2 ? m_zone.WalkPoint(path[1]) : goal) - m_me.pos;
            if (glm::length(dir) < 1.6f) dir = glm::vec2(0.0f);
            flags = 0;
            return;
        }
        if (m_enterTest == int(realms::Place::Shop) && !m_me.locked && m_place == realms::Place::World) { // test: to the shop's door
            const glm::vec2 goal = m_zone.Door(realms::Place::Shop);
            const auto path = m_zone.FindPath(m_zone.HexAt(m_me.pos), m_zone.HexAt(goal));
            dir = (path.size() > 2 ? m_zone.WalkPoint(path[1]) : goal) - m_me.pos;
            if (glm::length(dir) < 0.4f) dir = glm::vec2(0.0f);
            flags = 0;
            return;
        }
        if (m_cryptTest && !m_me.locked) { // or: to the crypt, through it (the hunt above fights what it meets), then the hoard and the crystal
            const bool valley = realms::IsSurface(m_realm);
            if (!valley && !m_chestKey && m_cryptKeyed) m_cryptDone = true; // the hoard has been opened: go home
            if (m_chestKey) m_cryptKeyed = true;
            if (!(valley && m_cryptDone)) {
                const glm::vec2 goal = valley ? m_zone.Gate() : m_chestKey ? m_zone.Chest() : m_cryptDone ? m_zone.Crystal() : m_zone.BossHall();
                const auto path = m_zone.FindPath(m_zone.HexAt(m_me.pos), m_zone.HexAt(goal));
                dir = (path.size() > 2 ? m_zone.WalkPoint(path[1]) : goal) - m_me.pos;
                if (glm::length(dir) < 0.6f) dir = glm::vec2(0.0f);
                flags = realms::kRun;
                return;
            }
        }
        if (m_gatherTest && !m_me.locked) { // or: walk from one resource to the next, gathering
            int best = -1;
            float bestD = 1e9f;
            for (std::size_t i = 0; i < m_zone.Nodes().size() && i < m_nodeGone.size(); ++i)
                if (!m_nodeGone[i] && realms::GatherYield(m_gear, m_zone.Nodes()[i].kind) > 0)
                    if (const float d = glm::distance(m_zone.Nodes()[i].pos, m_me.pos); d < bestD) bestD = d, best = int(i);
            if (best >= 0) {
                const glm::vec2 goal = m_zone.Nodes()[std::size_t(best)].pos;
                const auto path = m_zone.FindPath(m_zone.HexAt(m_me.pos), m_zone.HexAt(goal));
                dir = (path.size() > 1 ? m_zone.WalkPoint(path[1]) : goal) - m_me.pos;
                if (bestD < 1.5f) dir = glm::vec2(0.0f);
                flags = realms::kRun;
                return;
            }
        }
        static const realms::HexCoord stops[] = {{20, 6}, {24, 12}, {21, 21}, {12, 14}, {5, 14}, {19, 15}};
        if (m_tourPath.empty()) {
            const realms::HexCoord goal = stops[m_tourStop++ % std::size(stops)];
            m_tourPath = m_zone.FindPath(m_zone.HexAt(m_me.pos), goal);
            if (m_tourPath.empty()) m_tourPath = {goal};
        }
        while (!m_tourPath.empty() && glm::distance(m_me.pos, m_zone.WalkPoint(m_tourPath.front())) < 1.6f)
            m_tourPath.erase(m_tourPath.begin());
        if (m_tourPath.empty()) return;
        dir = m_zone.WalkPoint(m_tourPath.front()) - m_me.pos;
        flags = realms::kRun;
        // stuck against something for a while: skip to the next stop
        m_tourStuck = glm::distance(m_me.pos, m_tourLast) < 0.02f ? m_tourStuck + realms::kTickDt : 0.0f;
        m_tourLast = m_me.pos;
        if (m_tourStuck > 2.0f) {
            m_tourPath.clear();
            m_tourStuck = 0.0f;
        }
    }

    void UpdateAvatars(float dt) {
        for (auto& [id, a] : m_avatars) // a victory cheer plays once, then back to walking
            if (a.cheer > 0.0f && (a.cheer -= dt) <= 0.0f && a.model.Valid())
                if (auto* anim = a.model.TryGet<AnimatorComponent>()) {
                    anim->loop = true;
                    anim->UseBlendSpace(0.3f);
                }
        // Our own character: the prediction, plus the fading correction offset.
        m_correction *= std::exp(-dt * 10.0f);
        if (auto it = m_avatars.find(m_myId); it != m_avatars.end())
            SetAvatarPose(it->second, ShownPos(), m_me.yaw, m_me.speed, dt);

        // Everyone else: 100 ms (3 ticks) in the past, between the two snapshots around that moment.
        const double renderTick = m_serverTick - 3.0;
        for (auto& [id, a] : m_avatars) {
            if (id == m_myId || !a.seen || a.samples.empty()) continue;
            while (a.samples.size() >= 2 && a.samples[1].tick <= renderTick) a.samples.pop_front();
            const Sample& s0 = a.samples.front();
            if (a.samples.size() >= 2 && renderTick >= s0.tick) {
                const Sample& s1 = a.samples[1];
                const float t = float(std::clamp((renderTick - s0.tick) / std::max(0.001, s1.tick - s0.tick), 0.0, 1.0));
                const float yd = std::remainder(s1.yaw - s0.yaw, glm::two_pi<float>());
                SetAvatarPose(a, glm::mix(s0.pos, s1.pos, t), s0.yaw + yd * t, glm::mix(s0.speed, s1.speed, t), dt);
            } else {
                SetAvatarPose(a, s0.pos, s0.yaw, s0.speed, dt);
            }
        }
    }

    // ======================================================================================
    // Camera: high and angled, looking north, following the player
    // ======================================================================================
    // Where our character is drawn: between the last two movement steps (which run 30 times a second,
    // whatever the frame rate), plus the fading correction when the server disagreed.
    glm::vec2 ShownPos() const {
        const float t = std::clamp(m_inputClock / realms::kTickDt, 0.0f, 1.0f);
        return glm::mix(m_mePrev, m_me.pos, t) + m_correction;
    }

    void UpdateCamera(float dt) {
        glm::vec3 focus;
        float pitch = glm::radians(44.0f), dist = m_zoom, yaw = 0.0f;
        if (m_state == State::Playing) {
            const glm::vec2 p = ShownPos();
            focus = {p.x, 0.8f, p.y};
            yaw = m_viewYaw;
            if (!m_arena) { // turn the view: Q / E an eighth at a time, or hold the right mouse button and drag
                if (!ImGui::GetIO().WantTextInput) {
                    if (Input::WasKeyPressed(SDL_SCANCODE_Q)) m_viewYaw -= glm::quarter_pi<float>();
                    if (Input::WasKeyPressed(SDL_SCANCODE_E)) m_viewYaw += glm::quarter_pi<float>();
                }
                if (!ImGui::GetIO().WantCaptureMouse) {
                    if (Input::IsMouseDown(MouseButton::Right)) m_viewYaw -= Input::MouseDelta().x * 0.006f, m_camYaw = m_viewYaw;
                    if (float w = Input::ScrollDelta(); w != 0.0f) m_zoom = std::clamp(m_zoom * (w > 0 ? 0.9f : 1.1f), 14.0f, 45.0f);
                }
            }
        } else if (auto view = ViewTarget(m_view)) { // test: the in-game camera over an area
            const glm::vec2 c = m_zone.HexCenter(*view);
            focus = {c.x, 0.8f, c.y};
            if (m_view == "wide") dist = 110.0f, pitch = glm::radians(55.0f);
            if (m_view == "rim") dist = 70.0f, pitch = glm::radians(38.0f);
        } else if (m_preview.Valid()) { // title and character creation: close on the hero
            const glm::vec3 at = m_preview.Local().position;
            const bool face = m_creating && m_createTab == 0; // dressing: close on the face
            m_faceBlend += (float(face) - m_faceBlend) * std::min(1.0f, dt * 5.0f);
            m_maskBlend += (float(m_maskEditor) - m_maskBlend) * std::min(1.0f, dt * 5.0f); // painting the mask: right up to the face
            focus = {at.x, glm::mix(glm::mix(0.98f, 1.45f, m_faceBlend), 1.6f, m_maskBlend), at.z};
            yaw = 0.35f;
            dist = glm::mix(glm::mix(6.4f, 4.1f, m_faceBlend), 1.7f, m_maskBlend);
            pitch = glm::radians(glm::mix(glm::mix(9.0f, 4.0f, m_faceBlend), 2.0f, m_maskBlend));
        } else { // (no hero to show) a slow drift around the town
            const glm::vec2 c = m_zone.TownSquare();
            focus = {c.x, 0.0f, c.y};
            yaw = m_orbit;
            dist = 70.0f;
            pitch = glm::radians(40.0f);
        }
        const bool swing = m_state == State::Playing && m_camInit; // glide into and out of the tactics view
        const float k = swing ? 1.0f - std::exp(-dt * 4.0f) : 1.0f;
        // (the focus follows our character exactly: easing it made the character drift against the view)
        m_camFocus = m_state == State::Playing ? focus : m_camInit ? glm::mix(m_camFocus, focus, 1.0f - std::exp(-dt * 8.0f)) : focus;
        m_camYaw += std::remainder(yaw - m_camYaw, glm::two_pi<float>()) * (swing ? 1.0f - std::exp(-dt * 9.0f) : 1.0f);
        m_camPitch += (pitch - m_camPitch) * k;
        m_camDist += (dist - m_camDist) * k;
        m_camInit = true;
        const glm::vec3 back{std::sin(m_camYaw) * std::cos(m_camPitch), std::sin(m_camPitch), std::cos(m_camYaw) * std::cos(m_camPitch)};
        m_cameraEntity.Local().position = m_camFocus + back * m_camDist;
        m_cameraEntity.Local().rotation = glm::quatLookAt(-back, glm::vec3(0, 1, 0));
    }

    // ======================================================================================
    // UI
    // ======================================================================================
    ImFont* m_fontBody = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontTitle = nullptr;
    std::vector<std::uint8_t> m_bodyTtf, m_titleTtf;

    void InitUi() {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        ImGui_ImplSDL2_InitForOpenGL(GetWindow().Native(), GetWindow().GLContext());
        ImGui_ImplOpenGL3_Init("#version 410");
        if (auto b = fs::ReadBytes("assets/fonts/Nunito.ttf")) m_bodyTtf = std::move(*b);
        if (auto t = fs::ReadBytes("assets/fonts/LuckiestGuy-Regular.ttf")) m_titleTtf = std::move(*t);
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        auto add = [&](std::vector<std::uint8_t>& ttf, float size) -> ImFont* {
            return ttf.empty() ? io.Fonts->AddFontDefault() : io.Fonts->AddFontFromMemoryTTF(ttf.data(), int(ttf.size()), size, &cfg);
        };
        m_fontBody = add(m_bodyTtf, 26.0f);
        m_fontSmall = add(m_bodyTtf, 21.0f);
        m_fontTitle = add(m_titleTtf, 96.0f);
        ImGuiStyle& s = ImGui::GetStyle();
        ImGui::StyleColorsDark();
        // A dark glass look: deep navy panels, soft borders, an amber accent.
        s.WindowRounding = 14.0f;
        s.ChildRounding = 10.0f;
        s.FrameRounding = 8.0f;
        s.PopupRounding = 10.0f;
        s.TabRounding = 8.0f;
        s.GrabRounding = 8.0f;
        s.WindowPadding = ImVec2(24, 20);
        s.FramePadding = ImVec2(12, 7);
        s.ItemSpacing = ImVec2(10, 10);
        s.WindowBorderSize = 1.0f;
        s.ChildBorderSize = 1.0f;
        s.WindowTitleAlign = ImVec2(0.5f, 0.5f);
        s.SeparatorTextBorderSize = 1.0f;
        ImVec4* c = s.Colors;
        const ImVec4 panel(0.055f, 0.065f, 0.10f, 0.95f), slate(0.15f, 0.18f, 0.27f, 1.0f), slateHi(0.22f, 0.27f, 0.40f, 1.0f),
            accent(0.96f, 0.68f, 0.22f, 1.0f);
        c[ImGuiCol_WindowBg] = panel;
        c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.105f, 0.16f, 0.85f);
        c[ImGuiCol_PopupBg] = ImVec4(0.07f, 0.08f, 0.12f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(0.45f, 0.52f, 0.75f, 0.22f);
        c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = ImVec4(0.08f, 0.095f, 0.15f, 1.0f);
        c[ImGuiCol_Button] = slate;
        c[ImGuiCol_ButtonHovered] = slateHi;
        c[ImGuiCol_ButtonActive] = ImVec4(0.30f, 0.37f, 0.55f, 1.0f);
        c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.14f, 0.20f, 1.0f);
        c[ImGuiCol_FrameBgHovered] = slate;
        c[ImGuiCol_Header] = slate;
        c[ImGuiCol_HeaderHovered] = slateHi;
        c[ImGuiCol_Tab] = ImVec4(0.10f, 0.12f, 0.18f, 1.0f);
        c[ImGuiCol_TabHovered] = slateHi;
        c[ImGuiCol_TabActive] = ImVec4(0.26f, 0.21f, 0.12f, 1.0f);
        c[ImGuiCol_Separator] = ImVec4(0.45f, 0.52f, 0.75f, 0.25f);
        c[ImGuiCol_PlotHistogram] = accent;
        c[ImGuiCol_CheckMark] = accent;
        c[ImGuiCol_TableHeaderBg] = ImVec4(0.11f, 0.13f, 0.20f, 1.0f);
        c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.58f, 0.62f, 0.72f, 1.0f);
    }

    static void ShadowText(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 col, const std::string& t) {
        dl->AddText(f, size, ImVec2(p.x + 1.5f, p.y + 1.5f), IM_COL32(0, 0, 0, 170), t.c_str());
        dl->AddText(f, size, p, col, t.c_str());
    }

    void DrawUi() {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float k = ImGui::GetIO().FontGlobalScale;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (m_state == State::Playing) {
            if (m_arena) DrawArenaTags(dl, k);
            else if (!m_interior && m_opt.nameTags) DrawNameTags(dl, k);
            DrawChat(k);
            if (!m_cmdSay.empty() && (m_sayClock += ImGui::GetIO().DeltaTime) > 1.5f) { // (tests)
                m_sayClock = 0.0f;
                RunChat(m_cmdSay.front());
                m_cmdSay.erase(m_cmdSay.begin());
            }
            if (!ImGui::GetIO().WantTextInput) { // the menu: one window, a tab for each key
                if (Input::WasKeyPressed(SDL_SCANCODE_M)) m_showMap = !m_showMap;
                if (Input::WasKeyPressed(SDL_SCANCODE_J)) m_questLog = !m_questLog, m_talking = false;
                static const SDL_Scancode keys[] = {SDL_SCANCODE_C, SDL_SCANCODE_I, SDL_SCANCODE_TAB, SDL_SCANCODE_O, SDL_SCANCODE_H, SDL_SCANCODE_P};
                for (int t = 0; t < 6; ++t)
                    if (Input::WasKeyPressed(keys[t])) ToggleMenu(t);
            }
            Discover();
            bool usedF = false;
            m_dollShown = false;
            if (!m_arena) usedF = DrawInn(dl, k), DrawHud(dl, k), DrawParty(dl, k), DrawMenu(k);
            if (m_dollShown) { // (the inventory is up: the hero on show, wearing what they wear now)
                if (!m_doll) m_doll = std::make_unique<realms::client::Doll>();
                m_doll->Dress(CharacterClass(m_class), m_look, m_mask,
                              Worn());
                m_doll->Update(ImGui::GetIO().DeltaTime);
            }
            if (!m_arena && !m_myBattle && m_potions > 0 && m_hp < m_hpMax && !usedF &&
                ((Input::WasKeyPressed(SDL_SCANCODE_F) && !ImGui::GetIO().WantTextInput) || (m_autopilot && m_hp * 2 < m_hpMax && (m_potionWait -= ImGui::GetIO().DeltaTime) <= 0.0f))) {
                SendWorld(realms::WorldAction::DrinkPotion);
                m_potionWait = 1.5f;
            }
            DrawLoot(dl, k);
            if (m_autopilot && !m_gear.bag.empty() && !m_myBattle && !m_arena && (m_itemWait -= ImGui::GetIO().DeltaTime) <= 0.0f) { // test mode: wear what fits an empty slot, sell the rest
                const realms::ItemDef* item = realms::Item(m_gear.bag[0]);
                SendItem(item && !m_gear.equipped[int(item->slot)] ? realms::ItemAction::Equip : realms::ItemAction::Sell, 0);
                m_itemWait = 1.0f;
            }
            if (m_autopilot && m_progress.points > 0 && !m_myBattle && !m_arena && (m_spendWait -= ImGui::GetIO().DeltaTime) <= 0.0f) { // test mode
                realms::Writer w(Msg::SpendPoint);
                w.U8(std::uint8_t(m_progress.level % int(realms::Stat::Count)));
                Send(w, true);
                m_spendWait = 1.0f;
            }
            if (m_levelUpAt > 0.0f && m_clock >= m_levelUpAt) { // "Level 3!"
                m_levelUpAt = 0.0f;
                m_bannerText = std::format("Level {}!", m_progress.level);
                m_bannerTime = 0.0f;
                Audio::Play("assets/audio/victory.wav", 0.5f);
            }
            if (m_showMap && !m_arena && !m_interior) DrawMinimap(dl, k);
            if (!m_arena && !m_interior) DrawQuestTracker(dl, k);
            if (!m_interior) DrawWorldBoss(dl, k);
            if ((m_talking || m_questLog) && !m_arena && !m_interior) DrawQuests(k);
            if (m_arena) DrawBattleHud(dl, k);
            DrawBanner(dl, k);
            WatchForTips();
            DrawTips(k);
            const std::string info = std::format("{} in the realm   ping {} ms", m_avatars.size(), m_peer ? m_peer->roundTripTime : 0);
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(21.0f * k, FLT_MAX, 0, info.c_str());
            ShadowText(dl, m_fontSmall, 21.0f * k, ImVec2(screen.x - ts.x - 20 * k, 16 * k), IM_COL32(240, 240, 240, 230), info);
            if (Input::WasKeyPressed(SDL_SCANCODE_F3)) m_showNet = !m_showNet;
            if (m_showNet) {
                const std::string net = std::format("net: in {:.1f} KB/s, out {:.2f} KB/s, {:.0f} snapshots/s, {} unconfirmed moves, last correction {:.2f} m, {:.0f} FPS",
                                                    m_kbIn, m_kbOut, m_snapRate, m_pending.size(), m_lastCorrection, Fps());
                ShadowText(dl, m_fontSmall, 19.0f * k, ImVec2(20 * k, 16 * k), IM_COL32(200, 230, 255, 230), net);
            }
            if (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE) && !ImGui::GetIO().WantTextInput && m_place != realms::Place::World) {
                SendWorld(realms::WorldAction::Leave); // Esc indoors: back outside
            } else if (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE) && !ImGui::GetIO().WantTextInput && !m_escUsed) {
                LeaveRealm(); // back to your heroes (still logged in)
            }
            m_escUsed = false;
        } else if (!ViewTarget(m_view)) {
            DrawLogin(dl, k);
        }
        DrawSwirl();
    }

    void DrawArenaTags(ImDrawList* dl, float k) {
        glm::mat4 view, proj;
        glm::vec3 eye;
        if (!m_arena->CameraMatrices(GetWindow().AspectRatio(), view, proj, eye)) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const auto project = [&](glm::vec3 world, ImVec2& out) {
            const glm::vec4 clip = proj * view * glm::vec4(world, 1.0f);
            if (clip.w <= 0.0f) return false;
            out = ImVec2((clip.x / clip.w * 0.5f + 0.5f) * screen.x, (0.5f - clip.y / clip.w * 0.5f) * screen.y);
            return true;
        };
        for (const BattleArena::Label& l : m_arena->Labels()) { // a name and a health bar over every fighter
            ImVec2 c;
            if (!l.alive || !project(l.pos, c)) continue;
            const float size = (l.active ? 19.0f : 16.0f) * k;
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, l.text.c_str());
            const ImVec2 p(c.x - ts.x * 0.5f, c.y - ts.y - 9 * k);
            dl->AddText(m_fontSmall, size, ImVec2(p.x + 1.5f, p.y + 1.5f), IM_COL32(0, 0, 0, 200), l.text.c_str());
            dl->AddText(m_fontSmall, size, p, l.active ? IM_COL32(255, 220, 120, 255) : l.monster ? IM_COL32(255, 150, 135, 255) : IM_COL32(225, 235, 255, 255),
                        l.text.c_str());
            const float bw = 58.0f * k;
            const ImVec2 b0(c.x - bw * 0.5f, c.y - 7 * k), b1(c.x + bw * 0.5f, c.y);
            dl->AddRectFilled(ImVec2(b0.x - 1.5f, b0.y - 1.5f), ImVec2(b1.x + 1.5f, b1.y + 1.5f), IM_COL32(0, 0, 0, 200), 3.0f * k);
            dl->AddRectFilled(b0, ImVec2(b0.x + bw * std::clamp(l.hp, 0.0f, 1.0f), b1.y), l.monster ? IM_COL32(230, 70, 60, 255) : IM_COL32(90, 205, 95, 255), 2.0f * k);
        }
        for (const BattleArena::Floater& f : m_arena->Floaters()) { // damage and healing numbers
            ImVec2 c;
            if (!project(f.pos, c)) continue;
            const float size = (f.big ? 34.0f : 28.0f) * k * (1.0f + 0.4f * std::max(0.0f, 1.0f - f.age * 5.0f));
            const int a = int(255.0f * std::clamp((1.4f - f.age) / 0.4f, 0.0f, 1.0f));
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, f.text.c_str());
            dl->AddText(m_fontSmall, size, ImVec2(c.x - ts.x * 0.5f + 2, c.y - ts.y + 2), IM_COL32(0, 0, 0, a * 3 / 4), f.text.c_str());
            dl->AddText(m_fontSmall, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y), IM_COL32(int(f.color.r * 255), int(f.color.g * 255), int(f.color.b * 255), a),
                        f.text.c_str());
        }
        const char* help = "Q / E turn the view   wheel zooms";
        ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2(20 * k, screen.y - 44 * k), IM_COL32(230, 220, 200, 190), help);
    }

    static ImU32 GroundColor(realms::Ground g) {
        switch (g) {
            case realms::Ground::Cave: return IM_COL32(112, 104, 132, 255);
            case realms::Ground::Grass: return IM_COL32(118, 170, 84, 255);
            case realms::Ground::Forest: return IM_COL32(52, 112, 58, 255);
            case realms::Ground::River:
            case realms::Ground::Lake: return IM_COL32(70, 150, 210, 255);
            case realms::Ground::Mountain: return IM_COL32(120, 118, 112, 255);
            case realms::Ground::Hill: return IM_COL32(104, 140, 82, 255);
            case realms::Ground::Road:
            case realms::Ground::Bridge: return IM_COL32(196, 166, 112, 255);
            case realms::Ground::Town: return IM_COL32(214, 190, 120, 255);
            case realms::Ground::Ruins: return IM_COL32(140, 128, 120, 255);
            case realms::Ground::Farm: return IM_COL32(222, 196, 92, 255);
            case realms::Ground::Ice: return IM_COL32(214, 232, 244, 255);
            default: return IM_COL32(0, 0, 0, 255);
        }
    }

    // ------------------------------------------------------------------------------------------
    // The map: only what you have walked near is drawn; the rest is fog.
    // ------------------------------------------------------------------------------------------
    bool Discovered(realms::HexCoord h) const {
        return realms::Zone::InGrid(h) && m_discovered[std::size_t(h.r * realms::Zone::kCols + h.c)];
    }

    void Discover() { // everything within sight of where we stand
        const std::size_t n = std::size_t(realms::Zone::kCols * realms::Zone::kRows);
        if (m_discovered.size() != n) m_discovered.assign(n, 0);
        const realms::HexCoord here = m_zone.HexAt(m_me.pos);
        if (here == m_discoveredAt) return;
        m_discoveredAt = here;
        for (int dr = -4; dr <= 4; ++dr)
            for (int dc = -4; dc <= 4; ++dc) {
                const realms::HexCoord h{here.c + dc, here.r + dr};
                if (!realms::Zone::InGrid(h) || glm::distance(m_zone.HexCenter(h), m_me.pos) > 27.0f) continue;
                std::uint8_t& seen = m_discovered[std::size_t(h.r * realms::Zone::kCols + h.c)];
                if (!seen) seen = 1, m_discoveredDirty = true;
            }
        if (m_discoveredDirty && m_clock - m_discoveredSaved > 20.0f) SaveSettings();
    }

    // Draws the zone into the rectangle at `origin`, `size` wide. `detail`: area names and bigger markers.
    void DrawMap(ImDrawList* dl, ImVec2 origin, float size, float k, bool detail) {
        const glm::vec2 lo = m_zone.Min(), hi = m_zone.Max();
        const float scale = size / std::max(hi.x - lo.x, hi.y - lo.y);
        auto toMap = [&](glm::vec2 p) { return ImVec2(origin.x + (p.x - lo.x) * scale, origin.y + (p.y - lo.y) * scale); };
        const float r = realms::Zone::kHexWidth * 0.5f * scale * 1.16f;
        glm::vec2 regionSum[int(realms::Region::Count)] = {};
        int regionSeen[int(realms::Region::Count)] = {};
        for (int row = 0; row < realms::Zone::kRows; ++row)
            for (int col = 0; col < realms::Zone::kCols; ++col) {
                const realms::HexCoord h{col, row};
                const ImVec2 c = toMap(m_zone.HexCenter(h));
                ImVec2 pts[6];
                for (int i = 0; i < 6; ++i) {
                    const float a = glm::radians(60.0f * float(i) + 30.0f);
                    pts[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
                }
                const bool seen = Discovered(h);
                dl->AddConvexPolyFilled(pts, 6, seen ? GroundColor(m_zone.GroundAt(h)) : (((col + row) & 1) ? IM_COL32(30, 34, 48, 255) : IM_COL32(27, 31, 44, 255)));
                if (seen) regionSum[int(m_zone.RegionAt(h))] += m_zone.HexCenter(h), ++regionSeen[int(m_zone.RegionAt(h))];
            }
        const float dot = (detail ? 4.0f : 2.6f) * k;
        const bool valleyMap = realms::IsSurface(m_zone.Which()); // (the valley or the Darkwood: a town, an inn, a smith)
        const bool cryptDoor = true; // (each zone has its dungeon: the crypt, the Rootdeep)
        if (valleyMap && Discovered(m_zone.HexAt(m_zone.TownSquare()))) dl->AddCircle(toMap(m_zone.TownSquare()), dot * 2.0f, IM_COL32(120, 60, 20, 255), 0, 2.0f * k);
        const auto diamond = [&](glm::vec2 at, ImU32 color, const char* label) {
            if (!Discovered(m_zone.HexAt(at))) return;
            const ImVec2 c = toMap(at);
            const float h = dot * 1.6f;
            dl->AddQuadFilled(ImVec2(c.x, c.y - h), ImVec2(c.x + h, c.y), ImVec2(c.x, c.y + h), ImVec2(c.x - h, c.y), color);
            dl->AddQuad(ImVec2(c.x, c.y - h), ImVec2(c.x + h, c.y), ImVec2(c.x, c.y + h), ImVec2(c.x - h, c.y), IM_COL32(20, 10, 30, 255), 1.5f * k);
            if (detail) ShadowText(dl, m_fontSmall, 15.0f * k, ImVec2(c.x + h * 1.4f, c.y - h), IM_COL32(255, 235, 200, 255), label);
        };
        if (cryptDoor) diamond(m_zone.Gate(), IM_COL32(170, 110, 240, 255), valleyMap ? (m_zone.Which() == realms::Realm::Darkwood ? "Rootdeep" : m_zone.Which() == realms::Realm::Sunscar ? "Tomb" : "Crypt") : "Stairs");
        if (valleyMap)
            for (const realms::Zone::Way& way : m_zone.Ways())
                diamond(way.pos, IM_COL32(90, 200, 120, 255), way.to == realms::Realm::Valley ? "To the valley" : way.to == realms::Realm::Sunscar ? "To the Sunscar" : "To the Darkwood");
        if (valleyMap && m_wb.phase && m_realm == m_home) // the world boss (or where it will rise)
            diamond(m_wb.pos, IM_COL32(240, 70, 50, 255), m_wb.phase == 2 ? realms::WorldBossName(m_home) : "Rising soon");
        if (!valleyMap) diamond(m_zone.Chest(), IM_COL32(255, 205, 80, 255), "Hoard"), diamond(m_zone.Crystal(), IM_COL32(90, 230, 255, 255), "Crystal");
        if (valleyMap && Discovered(m_zone.HexAt(m_zone.Inn()))) { // the inn: a little house
            const ImVec2 c = toMap(m_zone.Inn());
            const float h = dot * 1.5f;
            dl->AddRectFilled(ImVec2(c.x - h, c.y - h * 0.3f), ImVec2(c.x + h, c.y + h), IM_COL32(120, 60, 20, 255));
            dl->AddTriangleFilled(ImVec2(c.x - h * 1.35f, c.y - h * 0.3f), ImVec2(c.x + h * 1.35f, c.y - h * 0.3f), ImVec2(c.x, c.y - h * 1.4f), IM_COL32(200, 70, 50, 255));
            if (detail) ShadowText(dl, m_fontSmall, 15.0f * k, ImVec2(c.x + h * 1.6f, c.y - h), IM_COL32(255, 235, 200, 255), "Inn");
        }
        if (valleyMap && Discovered(m_zone.HexAt(m_zone.Smith()))) { // the smith: an anvil-grey block
            const ImVec2 c = toMap(m_zone.Smith());
            const float h = dot * 1.4f;
            dl->AddRectFilled(ImVec2(c.x - h, c.y - h * 0.7f), ImVec2(c.x + h, c.y + h * 0.7f), IM_COL32(70, 76, 92, 255));
            dl->AddRect(ImVec2(c.x - h, c.y - h * 0.7f), ImVec2(c.x + h, c.y + h * 0.7f), IM_COL32(255, 160, 70, 255), 0.0f, 0, 1.5f * k);
            if (detail) ShadowText(dl, m_fontSmall, 15.0f * k, ImVec2(c.x - h * 5.2f, c.y - h), IM_COL32(255, 235, 200, 255), "Smith");
        }
        if (valleyMap && Discovered(m_zone.HexAt(m_zone.Shop()))) { // the shop: a gold coin
            const ImVec2 c = toMap(m_zone.Shop());
            const float h = dot * 1.3f;
            dl->AddCircleFilled(c, h, IM_COL32(240, 190, 60, 255));
            dl->AddCircle(c, h, IM_COL32(120, 80, 20, 255), 0, 1.5f * k);
            if (detail) ShadowText(dl, m_fontSmall, 15.0f * k, ImVec2(c.x + h * 1.6f, c.y + h * 0.2f), IM_COL32(255, 235, 200, 255), "Shop");
        }
        for (auto& [id, a] : m_avatars) { // players and skeletons in sight (never in the fog)
            if (id == m_myId || !a.seen || !a.root.Valid()) continue;
            const glm::vec3 p = a.root.Local().position;
            if (Discovered(m_zone.HexAt({p.x, p.z}))) dl->AddCircleFilled(toMap({p.x, p.z}), dot, IM_COL32(250, 250, 250, 230));
        }
        for (const PartyMember& m : m_party) // your party: wherever they are on this map, fog or not, named on the big map
            if (m.id != m_myId && m.realm == int(m_realm)) {
                const ImVec2 at = toMap(m.pos);
                dl->AddCircleFilled(at, dot * 1.5f, IM_COL32(90, 230, 130, 255));
                dl->AddCircle(at, dot * 1.5f, IM_COL32(10, 40, 20, 255), 0, 1.5f * k);
                if (detail) ShadowText(dl, m_fontSmall, 15.0f * k, ImVec2(at.x + dot * 2.0f, at.y - 8 * k), IM_COL32(170, 255, 190, 255), m.name);
            }
        for (const auto& [id, mv] : m_monsters)
            if (mv.visible && mv.dying < 0.0f && mv.root.Valid()) {
                const glm::vec3 p = mv.root.Local().position;
                if (Discovered(m_zone.HexAt({p.x, p.z}))) dl->AddCircleFilled(toMap({p.x, p.z}), dot, IM_COL32(230, 60, 50, 255));
            }
        for (const auto& [id, b] : m_battles)
            if (Discovered(m_zone.HexAt(b.centre))) dl->AddCircle(toMap(b.centre), b.radius * scale, IM_COL32(255, 190, 80, 255), 0, 2.0f * k);
        if (detail) // the names of the areas found so far
            for (int reg = 0; reg < int(realms::Region::Count); ++reg) {
                if (regionSeen[reg] < 6 || reg == int(realms::Region::Meadows)) continue;
                const char* name = realms::RegionName(realms::Region(reg), m_realm);
                const ImVec2 at = toMap(regionSum[reg] / float(regionSeen[reg]));
                const ImVec2 ts = m_fontSmall->CalcTextSizeA(18.0f * k, FLT_MAX, 0, name);
                ShadowText(dl, m_fontSmall, 18.0f * k, ImVec2(at.x - ts.x * 0.5f, at.y - ts.y * 0.5f), IM_COL32(255, 245, 220, 245), name);
            }
        // us: an arrow pointing the way we face
        const ImVec2 me = toMap(m_me.pos);
        const glm::vec2 f(-std::sin(m_me.yaw), -std::cos(m_me.yaw)), side(-f.y, f.x);
        const float a = (detail ? 9.0f : 7.0f) * k;
        const auto pt = [&](glm::vec2 v) { return ImVec2(me.x + v.x, me.y + v.y); };
        dl->AddTriangleFilled(pt(f * a), pt(-f * a * 0.6f + side * a * 0.65f), pt(-f * a * 0.6f - side * a * 0.65f), IM_COL32(255, 205, 70, 255));
        dl->AddTriangle(pt(f * a), pt(-f * a * 0.6f + side * a * 0.65f), pt(-f * a * 0.6f - side * a * 0.65f), IM_COL32(40, 20, 0, 255), 1.5f * k);
    }

    float MapHeightFor(float size) const {
        const glm::vec2 lo = m_zone.Min(), hi = m_zone.Max();
        return (hi.y - lo.y) * size / std::max(hi.x - lo.x, hi.y - lo.y);
    }

    // ------------------------------------------------------------------------------------------
    // Day and night: the realm's clock (the server's, Msg::Clock), and the light that follows it on the surface.
    // ------------------------------------------------------------------------------------------
    float DayNow() const {
        if (m_hourFixed >= 0.0f) return m_hourFixed / 24.0f;
        return realms::DayFraction(std::int64_t(std::time(nullptr)) + m_clockOffset);
    }

    void UpdateDaylight() {
        if (!m_sun.Valid() || !realms::IsSurface(m_zone.Which())) {
            realms::client::g_night = 0.0f;
            return;
        }
        const float f = DayNow();
        const float height = std::cos((f - 0.52f) * glm::two_pi<float>() * 0.85f); // the sun: up from about 5 am, down at 7:30 pm, highest at 12:30
        const float day = glm::smoothstep(-0.12f, 0.2f, height);                    // 0 night .. 1 day
        const float dusk = std::exp(-((height - 0.04f) * (height - 0.04f)) / (0.13f * 0.13f)); // the glow round sunrise and sunset
        realms::client::g_night = 1.0f - day;
        Environment& env = m_world.environment;
        const Environment& base = m_dayEnv;
        const glm::vec3 nightZenith(0.012f, 0.02f, 0.06f), nightHorizon(0.04f, 0.055f, 0.11f), glow(0.62f, 0.3f, 0.12f);
        env.skyZenith = glm::mix(nightZenith, base.skyZenith, day);
        env.skyHorizon = glm::mix(nightHorizon, base.skyHorizon, day) + glow * dusk * 0.8f;
        env.groundColor = base.groundColor * glm::mix(0.2f, 1.0f, day);
        env.ambientIntensity = base.ambientIntensity * glm::mix(0.32f, 1.0f, day);
        env.exposure = base.exposure * glm::mix(1.1f, 1.0f, day);
        env.fogDensity = base.fogDensity * glm::mix(1.6f, 1.0f, day);
        // the sun across the sky by day (never lower than a long-shadow angle), the moon by night
        const float azimuth = f * glm::two_pi<float>() + 2.2f;
        const float elevation = day > 0.0f && height > -0.05f ? glm::mix(0.42f, 1.05f, std::clamp(height, 0.0f, 1.0f)) : glm::mix(0.6f, 1.0f, std::clamp(-height, 0.0f, 1.0f));
        const float moonAz = height > -0.05f ? azimuth : azimuth + glm::pi<float>();
        const glm::vec3 toLight(std::cos(moonAz) * std::cos(elevation), std::sin(elevation), std::sin(moonAz) * std::cos(elevation));
        m_sun.Local().rotation = glm::quatLookAt(-toLight, glm::vec3(0, 1, 0));
        if (auto* light = m_sun.TryGet<LightComponent>()) {
            const glm::vec3 moon(0.5f, 0.6f, 1.0f), sunset(1.0f, 0.55f, 0.3f);
            light->color = glm::mix(moon, glm::mix(m_sunDay.color, sunset, std::min(1.0f, dusk * 0.9f)), day);
            light->intensity = m_sunDay.intensity * glm::mix(0.12f, 1.0f, day) * (1.0f - 0.35f * dusk * day); // (a softer sun as it sets)
        }
        for (Entity& lamp : m_lamps)
            if (auto* light = lamp.TryGet<LightComponent>()) light->intensity = 7.0f * (1.0f - day);
    }

    // "Day  14:00" / "Night  23:20", over the small map's corner
    void DrawClock(ImDrawList* dl, ImVec2 at, float k) {
        const float f = DayNow();
        const int minutes = int(f * 24.0f * 60.0f);
        const bool night = realms::IsNight(f);
        const std::string text = std::format("{}  {:02}:{:02}", night ? "Night" : "Day", minutes / 60, (minutes % 60) / 10 * 10);
        const ImVec2 ts = m_fontSmall->CalcTextSizeA(16.0f * k, FLT_MAX, 0, text.c_str());
        dl->AddRectFilled(ImVec2(at.x - 4 * k, at.y - 2 * k), ImVec2(at.x + ts.x + 26 * k, at.y + ts.y + 2 * k), IM_COL32(10, 12, 20, 170), 6.0f * k);
        const ImVec2 dot(at.x + 8 * k, at.y + ts.y * 0.5f);
        if (night) {
            dl->AddCircleFilled(dot, 6.0f * k, IM_COL32(220, 225, 255, 255));
            dl->AddCircleFilled(ImVec2(dot.x + 3 * k, dot.y - 2 * k), 5.0f * k, IM_COL32(10, 12, 20, 255)); // a crescent
        } else {
            dl->AddCircleFilled(dot, 6.0f * k, IM_COL32(255, 205, 80, 255));
        }
        dl->AddText(m_fontSmall, 16.0f * k, ImVec2(at.x + 20 * k, at.y), night ? IM_COL32(190, 200, 255, 255) : IM_COL32(255, 235, 190, 255), text.c_str());
    }

    void DrawMinimap(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float size = 230.0f * k, height = MapHeightFor(size);
        const ImVec2 origin(screen.x - size - 22 * k, 50 * k);
        const ImVec2 p0(origin.x - 8 * k, origin.y - 8 * k), p1(origin.x + size + 8 * k, origin.y + height + 34 * k);
        dl->AddRectFilled(p0, p1, IM_COL32(14, 17, 26, 225), 12.0f * k);
        dl->AddRect(p0, p1, IM_COL32(120, 135, 190, 70), 12.0f * k, 0, 1.5f * k);
        dl->PushClipRect(origin, ImVec2(origin.x + size, origin.y + height), true);
        DrawMap(dl, origin, size, k, false);
        if (realms::IsSurface(m_realm)) DrawClock(dl, ImVec2(origin.x + 6 * k, origin.y + 6 * k), k);
        dl->PopClipRect();
        const std::string where = realms::RegionName(m_region, m_realm);
        const ImVec2 ts = m_fontSmall->CalcTextSizeA(18.0f * k, FLT_MAX, 0, where.c_str());
        dl->AddText(m_fontSmall, 18.0f * k, ImVec2(origin.x + (size - ts.x) * 0.5f, origin.y + height + 5 * k), IM_COL32(255, 228, 170, 255), where.c_str());
    }

    // ------------------------------------------------------------------------------------------
    // The heads-up display: who we are (top left) and the menu bar (bottom centre).
    // ------------------------------------------------------------------------------------------
    void ToggleMenu(int tab) {
        if (m_showSheet && m_menuTab == tab) m_showSheet = false;
        else m_showSheet = true, m_menuTab = tab, m_menuTabPending = true;
    }

    void DrawHud(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const CharacterClass cls = CharacterClass(m_class);
        static const ImU32 classColor[] = {IM_COL32(90, 140, 230, 255), IM_COL32(220, 90, 70, 255), IM_COL32(170, 110, 240, 255), IM_COL32(90, 200, 130, 255),
                                           IM_COL32(230, 180, 70, 255)};
        // --- the hero plate ---
        const ImVec2 p0(20 * k, 18 * k), p1(p0.x + 340 * k, p0.y + 112 * k);
        dl->AddRectFilled(p0, p1, IM_COL32(14, 17, 26, 225), 14.0f * k);
        dl->AddRect(p0, p1, IM_COL32(120, 135, 190, 70), 14.0f * k, 0, 1.5f * k);
        const ImVec2 badge(p0.x + 42 * k, p0.y + 46 * k); // the level, in the class's colour
        dl->AddCircleFilled(badge, 29 * k, classColor[m_class]);
        dl->AddCircle(badge, 29 * k, IM_COL32(255, 255, 255, 60), 0, 2.0f * k);
        const std::string level = std::to_string(m_progress.level);
        const ImVec2 ls = m_fontBody->CalcTextSizeA(30.0f * k, FLT_MAX, 0, level.c_str());
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(badge.x - ls.x * 0.5f, badge.y - ls.y * 0.5f), IM_COL32(255, 255, 255, 255), level);
        dl->AddText(m_fontSmall, 21.0f * k, ImVec2(p0.x + 84 * k, p0.y + 9 * k), IM_COL32(255, 240, 210, 255), m_name.c_str());
        dl->AddText(m_fontSmall, 16.0f * k, ImVec2(p0.x + 84 * k, p0.y + 33 * k), IM_COL32(160, 170, 195, 255),
                    std::format("Level {} {}", m_progress.level, realms::ClassName(cls)).c_str());
        const std::string gold = std::format("{} g", m_gear.gold);
        const ImVec2 gs = m_fontSmall->CalcTextSizeA(17.0f * k, FLT_MAX, 0, gold.c_str());
        dl->AddText(m_fontSmall, 17.0f * k, ImVec2(p1.x - gs.x - 16 * k, p0.y + 11 * k), IM_COL32(255, 210, 90, 255), gold.c_str());
        const std::string flasks = std::format("{} potion{}", m_potions, m_potions == 1 ? "" : "s");
        const ImVec2 fs = m_fontSmall->CalcTextSizeA(15.0f * k, FLT_MAX, 0, flasks.c_str());
        dl->AddText(m_fontSmall, 15.0f * k, ImVec2(p1.x - fs.x - 16 * k, p0.y + 34 * k), IM_COL32(240, 130, 150, 255), flasks.c_str());
        // health: what is left after the last battle
        const float health = std::clamp(float(m_hp) / float(m_hpMax), 0.0f, 1.0f);
        const bool hurt = health < 0.35f;
        const ImVec2 h0(p0.x + 84 * k, p0.y + 57 * k), h1(p1.x - 16 * k, p0.y + 75 * k);
        dl->AddRectFilled(h0, h1, IM_COL32(40, 44, 66, 255), 6.0f * k);
        if (health > 0.0f)
            dl->AddRectFilled(h0, ImVec2(h0.x + (h1.x - h0.x) * health, h1.y),
                              hurt ? IM_COL32(225, 70, 60, int(215 + 40 * std::sin(m_clock * 6.0f))) : health < 0.7f ? IM_COL32(225, 180, 60, 255) : IM_COL32(80, 200, 105, 255), 6.0f * k);
        const std::string hpText = std::format("{} / {}", m_hp, m_hpMax);
        const ImVec2 hs = m_fontSmall->CalcTextSizeA(14.0f * k, FLT_MAX, 0, hpText.c_str());
        ShadowText(dl, m_fontSmall, 14.0f * k, ImVec2((h0.x + h1.x - hs.x) * 0.5f, (h0.y + h1.y - hs.y) * 0.5f), IM_COL32(255, 255, 255, 255), hpText);
        const float frac = m_progress.level >= realms::kMaxLevel ? 1.0f : std::clamp(float(m_progress.xp) / float(m_xpNext), 0.0f, 1.0f);
        const ImVec2 b0(p0.x + 84 * k, p0.y + 82 * k), b1(p1.x - 16 * k, p0.y + 89 * k);
        dl->AddRectFilled(b0, b1, IM_COL32(40, 44, 66, 255), 4.0f * k);
        if (frac > 0.0f) dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * frac, b1.y), IM_COL32(245, 175, 60, 255), 4.0f * k);
        const std::string xp = m_progress.level >= realms::kMaxLevel ? std::string("max level") : std::format("{} / {} XP", m_progress.xp, m_xpNext);
        dl->AddText(m_fontSmall, 13.0f * k, ImVec2(b0.x, b1.y + 1 * k), IM_COL32(150, 160, 185, 255), xp.c_str());
        if (m_hp < m_hpMax && !m_myBattle) { // wounds don't mend by themselves
            const std::string tip = m_potions > 0 ? std::format("Wounded: sleep at the inn in town, or press F to drink a potion (+{})", realms::kPotionHeal)
                                                  : std::string("Wounded: sleep at the inn in town");
            ShadowText(dl, m_fontSmall, 17.0f * k, ImVec2(p0.x + 6 * k, p1.y + 6 * k), hurt ? IM_COL32(255, 150, 130, 255) : IM_COL32(225, 225, 235, 200), tip);
        }

        // --- the menu bar ---
        struct Item {
            const char* label;
            const char* key;
            int tab;
            bool badge;
        };
        const Item items[] = {{"Character", "C", 0, m_progress.points > 0}, {"Inventory", "I", 1, m_newLoot}, {"Map", "Tab", 2, false}, {"Social", "O", 3, m_invite.from != 0}, {"Help", "H", 4, false}, {"Settings", "P", 5, false}};
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - 14 * k), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * k, 8 * k));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16 * k, 8 * k));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * k, 8 * k));
        ImGui::PushFont(m_fontSmall);
        if (ImGui::Begin("##menubar", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
            for (const Item& it : items) {
                if (it.tab) ImGui::SameLine();
                const bool on = m_showSheet && m_menuTab == it.tab;
                if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
                if (ImGui::Button(std::format("{}  [{}]", it.label, it.key).c_str())) ToggleMenu(it.tab);
                if (on) ImGui::PopStyleColor();
                if (it.badge) { // a pulsing dot: something new here
                    const ImVec2 mx = ImGui::GetItemRectMax(), mn = ImGui::GetItemRectMin();
                    ImGui::GetForegroundDrawList()->AddCircleFilled(ImVec2(mx.x - 4 * k, mn.y + 4 * k), (5.0f + std::sin(m_clock * 6.0f)) * k, IM_COL32(110, 240, 130, 255));
                }
            }
        }
        ImGui::End();
        ImGui::PopFont();
        ImGui::PopStyleVar(3);
        if (m_progress.points > 0 && !m_showSheet) {
            const std::string tip = std::format("{} stat point{} to spend - press C", m_progress.points, m_progress.points == 1 ? "" : "s");
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(18.0f * k, FLT_MAX, 0, tip.c_str());
            ShadowText(dl, m_fontSmall, 18.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y - 92 * k), IM_COL32(140, 255, 150, int(190 + 65 * std::sin(m_clock * 5.0f))), tip);
        }
    }

    // ------------------------------------------------------------------------------------------
    // The menu: Character | Inventory | Map | Help
    // ------------------------------------------------------------------------------------------
    static ImVec4 RarityColor(const realms::ItemDef& item) {
        return item.rarity == realms::Rarity::Rare ? ImVec4(1.0f, 0.66f, 0.3f, 1.0f) : item.rarity == realms::Rarity::Uncommon ? ImVec4(0.45f, 0.78f, 1.0f, 1.0f) : ImVec4(0.95f, 0.95f, 0.97f, 1.0f);
    }

    void DrawMenu(float k) {
        if (!m_showSheet) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.47f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(900 * k, 700 * k), ImGuiCond_Always);
        ImGui::PushFont(m_fontSmall);
        if (ImGui::Begin("Ember Realms", &m_showSheet, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize)) {
            if (ImGui::BeginTabBar("menu")) {
                static const char* names[] = {"  Character  ", "  Inventory  ", "  Map  ", "  Social  ", "  Help  ", "  Settings  "};
                for (int t = 0; t < 6; ++t) {
                    const ImGuiTabItemFlags flags = (m_menuTabPending && m_menuTab == t) ? ImGuiTabItemFlags_SetSelected : 0;
                    if (!ImGui::BeginTabItem(names[t], nullptr, flags)) continue;
                    if (!m_menuTabPending) m_menuTab = t;
                    ImGui::Spacing();
                    if (t == 0) CharacterTab(k);
                    else if (t == 1) InventoryTab(k);
                    else if (t == 2) MapTab(k);
                    else if (t == 3) SocialTab(k);
                    else if (t == 4) HelpTab();
                    else SettingsTab(k);
                    ImGui::EndTabItem();
                }
                m_menuTabPending = false;
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
        ImGui::PopFont();
    }

    void CharacterTab(float k) {
        const CharacterClass cls = CharacterClass(m_class);
        const realms::UnitStats grown = realms::HeroStats(cls, m_progress), gear = realms::GearBonus(m_gear), now = realms::HeroStats(cls, m_progress, m_gear),
                                ab = realms::AbilityBonus(cls, m_progress);
        realms::UnitStats base = realms::HeroStats(cls, realms::Progress{}); // the class alone, before its ability scores
        {
            const realms::UnitStats ab0 = realms::AbilityBonus(cls, realms::Progress{});
            base.hp -= ab0.hp, base.physAttack -= ab0.physAttack, base.magicAttack -= ab0.magicAttack, base.magicDefense -= ab0.magicDefense, base.speed -= ab0.speed;
        }
        const bool locked = m_myBattle != 0;
        ImGui::PushFont(m_fontBody);
        ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.7f, 1.0f), "%s", m_name.c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("  Level %d %s", int(m_progress.level), realms::ClassName(cls));
        if (m_progress.level < realms::kMaxLevel) {
            ImGui::ProgressBar(float(m_progress.xp) / float(m_xpNext), ImVec2(-1, 20 * k),
                               std::format("{} / {} experience to level {}", m_progress.xp, m_xpNext, m_progress.level + 1).c_str());
        } else {
            ImGui::ProgressBar(1.0f, ImVec2(-1, 20 * k), "Highest level reached");
        }
        if (locked) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.5f, 1.0f), "In a battle: stat points and gear can't be changed until it's over.");
        ImGui::Spacing();
        // --- the six ability scores (D&D) ---
        {
            const float boxW = (ImGui::GetContentRegionAvail().x - 5 * ImGui::GetStyle().ItemSpacing.x) / 6.0f;
            const realms::Ability key = realms::KeyAbility(cls);
            for (int i = 0; i < 6; ++i) {
                const auto a = realms::Ability(i);
                if (i) ImGui::SameLine();
                ImGui::PushID(100 + i);
                ImGui::PushStyleColor(ImGuiCol_Border, a == key ? ImVec4(1.0f, 0.75f, 0.3f, 0.8f) : ImVec4(0.45f, 0.52f, 0.75f, 0.22f));
                ImGui::BeginChild("ab", ImVec2(boxW, ImGui::GetTextLineHeightWithSpacing() * 2.0f + ImGui::GetFrameHeight() * 0.0f + 2.0f * ImGui::GetStyle().WindowPadding.y - 10 * k), true,
                                  ImGuiWindowFlags_NoScrollbar);
                const int score = m_progress.ability[i], mod = realms::Mod(score);
                ImGui::TextColored(a == key ? ImVec4(1.0f, 0.82f, 0.4f, 1.0f) : ImVec4(0.75f, 0.78f, 0.88f, 1.0f), "%s", realms::AbilityShort(a));
                ImGui::SameLine(boxW - 50 * k);
                if (m_progress.asi > 0 && !locked && score < realms::kAbilityMax) {
                    if (ImGui::SmallButton("+")) {
                        realms::Writer w(Msg::SpendPoint);
                        w.U8(std::uint8_t(10 + i)); // (10..15: ability points)
                        Send(w, true);
                    }
                }
                ImGui::PushFont(m_fontBody);
                ImGui::Text("%d", score);
                ImGui::PopFont();
                ImGui::SameLine();
                ImGui::TextColored(mod > 0 ? ImVec4(0.6f, 0.95f, 0.62f, 1.0f) : mod < 0 ? ImVec4(1.0f, 0.55f, 0.5f, 1.0f) : ImVec4(0.6f, 0.62f, 0.7f, 1.0f), "%+d", mod);
                ImGui::EndChild();
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s %d (%+d)\n%s%s", realms::AbilityName(a), score, mod, realms::AbilityEffect(a), a == key ? "\nYour attacks roll with this." : "");
                ImGui::PopID();
            }
            ImGui::TextColored(ImVec4(0.85f, 0.88f, 1.0f, 1.0f), "Armor Class %d", now.ac);
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.85f, 0.88f, 1.0f, 1.0f), "    To-hit d20%+d", now.toHit);
            ImGui::SameLine();
            ImGui::TextDisabled("  (proficiency %+d, %s %+d)    Shop prices %+d%%", realms::Proficiency(m_progress.level), realms::AbilityShort(key),
                                m_progress.AbilityMod(key), -5 * m_progress.AbilityMod(realms::Ability::Cha));
            if (m_progress.asi > 0)
                ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.4f, 1.0f), "%d ability point%s to spend (from levels 4, 8, 12, 16, 19): press + on an ability.", int(m_progress.asi), m_progress.asi == 1 ? "" : "s");
        }
        if (m_progress.points > 0) ImGui::TextColored(ImVec4(0.55f, 1.0f, 0.6f, 1.0f), "%d stat point%s to spend: press + beside a stat.", int(m_progress.points), m_progress.points == 1 ? "" : "s");
        else ImGui::TextDisabled("You earn one stat point every level.");

        // One card a stat: the total, where it comes from, and a + to put a point in.
        struct Row {
            const char* name;
            const char* hint;
            realms::Stat stat;
            int base, level, points, ability, gear, total;
            ImVec4 color;
        };
        const int hpLevel = realms::kHpPerLevel * (m_progress.level - 1);
        const Row rows[] = {
            {"Health Points", "How much damage you can take.", realms::Stat::Vitality, base.hp, hpLevel, grown.hp - base.hp - hpLevel - ab.hp, ab.hp, gear.hp, now.hp, {0.45f, 0.9f, 0.5f, 1}},
            {"Physical Attack", "Weapon blows and arrows.", realms::Stat::Strength, base.physAttack, 0, grown.physAttack - base.physAttack - ab.physAttack, ab.physAttack, gear.physAttack, now.physAttack, {1.0f, 0.6f, 0.4f, 1}},
            {"Magic Attack", "Spells.", realms::Stat::Intellect, base.magicAttack, 0, grown.magicAttack - base.magicAttack - ab.magicAttack, ab.magicAttack, gear.magicAttack, now.magicAttack, {0.75f, 0.6f, 1.0f, 1}},
            {"Physical Defense", "Halved, then taken off weapon blows that land.", realms::Stat::Guard, base.physDefense, 0, grown.physDefense - base.physDefense, 0, gear.physDefense, now.physDefense, {0.6f, 0.75f, 1.0f, 1}},
            {"Magic Defense", "Halved, then taken off spells that land.", realms::Stat::Spirit, base.magicDefense, 0, grown.magicDefense - base.magicDefense - ab.magicDefense, ab.magicDefense, gear.magicDefense, now.magicDefense, {0.55f, 0.9f, 0.95f, 1}},
            {"Speed", "How often your turn comes.", realms::Stat::Speed, base.speed, 0, grown.speed - base.speed - ab.speed, ab.speed, gear.speed, now.speed, {1.0f, 0.85f, 0.4f, 1}},
        };
        const float cardW = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f, cardH = ImGui::GetFrameHeight() + ImGui::GetTextLineHeightWithSpacing() + 2.0f * ImGui::GetStyle().WindowPadding.y - 6 * k;
        for (int i = 0; i < 6; ++i) {
            const Row& r = rows[i];
            if (i % 2) ImGui::SameLine();
            ImGui::PushID(i);
            ImGui::BeginChild("stat", ImVec2(cardW, cardH), true, ImGuiWindowFlags_NoScrollbar);
            ImGui::TextColored(r.color, "%s", r.name);
            ImGui::SameLine(cardW - 118 * k);
            ImGui::PushFont(m_fontBody);
            ImGui::Text("%4d", r.total);
            ImGui::PopFont();
            ImGui::SameLine(cardW - 52 * k);
            ImGui::BeginDisabled(m_progress.points == 0 || locked);
            if (ImGui::Button("+", ImVec2(34 * k, 0))) {
                realms::Writer w(Msg::SpendPoint);
                w.U8(std::uint8_t(r.stat));
                Send(w, true);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s: %s a point", realms::StatName(r.stat), realms::StatEffect(r.stat));
            ImGui::EndDisabled();
            std::string from = std::format("{} class", r.base);
            if (r.level) from += std::format("  +{} lvl", r.level);
            if (r.points) from += std::format("  +{} points", r.points);
            if (r.ability) from += std::format("  {:+} abil.", r.ability);
            if (r.gear) from += std::format("  {:+} gear", r.gear);
            ImGui::TextDisabled("%s", from.c_str());
            ImGui::EndChild();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.hint);
            ImGui::PopID();
        }
        ImGui::Spacing();
        ImGui::TextDisabled("Move %d tiles    Jump %d steps    Reach %d tile%s    Attacks with %s", now.move, now.jump, now.range, now.range == 1 ? "" : "s",
                            now.magic ? "Magic Attack" : "Physical Attack");
        ImGui::TextColored(m_hp < m_hpMax ? ImVec4(1.0f, 0.75f, 0.5f, 1.0f) : ImVec4(0.6f, 0.9f, 0.65f, 1.0f), "Health now %d / %d", m_hp, m_hpMax);
        ImGui::SameLine();
        ImGui::TextDisabled("    %d of %d potions.  Health is kept between battles: sleep at the inn, or drink a potion (F).", m_potions, realms::kPotionsMax);
        ImGui::SeparatorText(std::format("{} abilities  (in battle: 1, 2, 3)", realms::ClassName(cls)).c_str());
        for (int slot = 0; slot < realms::kSkillSlots; ++slot) {
            const realms::SkillDef& sk = realms::ClassSkill(cls, slot);
            const bool open = m_progress.level >= sk.level;
            ImGui::TextColored(open ? ImVec4(1.0f, 0.85f, 0.5f, 1.0f) : ImVec4(0.5f, 0.53f, 0.6f, 1.0f), "%d  %s", slot + 1, sk.name);
            ImGui::SameLine(220 * k);
            ImGui::TextDisabled(open ? "rests %d turn%s" : "level %d", open ? int(sk.cooldown) : int(sk.level), sk.cooldown == 1 ? "" : "s");
            ImGui::SameLine(360 * k);
            ImGui::TextColored(open ? ImVec4(0.85f, 0.86f, 0.9f, 1.0f) : ImVec4(0.5f, 0.53f, 0.6f, 1.0f), "%s", sk.text);
        }
    }

    // "+3 Phys Attack, -1 Speed" compared with what's worn in that slot now.
    void CompareLine(const realms::ItemDef& item) {
        const realms::ItemDef* worn = realms::Item(m_gear.equipped[int(item.slot)]);
        const int d[] = {item.physAttack - (worn ? worn->physAttack : 0),     item.magicAttack - (worn ? worn->magicAttack : 0),
                         item.physDefense - (worn ? worn->physDefense : 0),   item.magicDefense - (worn ? worn->magicDefense : 0),
                         item.hp - (worn ? worn->hp : 0),                     item.speed - (worn ? worn->speed : 0)};
        static const char* names[] = {"P.Atk", "M.Atk", "P.Def", "M.Def", "HP", "Speed"};
        ImGui::TextDisabled(worn ? "If worn:" : "Empty slot:");
        bool any = false;
        for (int i = 0; i < 6; ++i) {
            if (!d[i]) continue;
            ImGui::SameLine();
            ImGui::TextColored(d[i] > 0 ? ImVec4(0.5f, 1.0f, 0.55f, 1.0f) : ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%+d %s", d[i], names[i]);
            any = true;
        }
        if (!any) {
            ImGui::SameLine();
            ImGui::TextDisabled("no change");
        }
    }

    // An item's picture (assets/ui/items.png: 128 x 128 each, 8 to a row, by item id) on a square tinted by its
    // rarity; an empty square for nothing (0).
    void ItemIcon(std::uint8_t id, float size) {
        static ember::Handle<ember::Texture> atlas;
        static bool tried = false;
        if (!tried) {
            tried = true;
            ember::TextureDesc desc;
            desc.srgb = false; // (the menus draw colours as they are)
            desc.flipVertically = false;
            desc.wrap = ember::TextureWrap::ClampToEdge;
            atlas = ember::Assets::LoadTexture("assets/ui/items.png", desc);
        }
        const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + size, at.y + size);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const realms::ItemDef* item = realms::Item(id);
        ImVec4 tint = item ? RarityColor(*item) : ImVec4(0.4f, 0.42f, 0.5f, 1.0f);
        dl->AddRectFilled(at, end, ImGui::GetColorU32(ImVec4(tint.x * 0.22f, tint.y * 0.22f, tint.z * 0.22f, 0.9f)), 6.0f);
        dl->AddRect(at, end, ImGui::GetColorU32(ImVec4(tint.x, tint.y, tint.z, item ? 0.55f : 0.18f)), 6.0f);
        const ember::Texture* tex = ember::Assets::Get(atlas);
        if (item && tex && tex->Width() >= 128) {
            constexpr int kCell = 128, kCols = 8;
            const float w = float(tex->Width()), h = float(tex->Height());
            const int c = (id - 1) % kCols, r = (id - 1) / kCols;
            if ((r + 1) * kCell <= int(h)) {
                const float pad = size * 0.06f;
                dl->AddImage(ImTextureID(std::uintptr_t(tex->Id())), ImVec2(at.x + pad, at.y + pad), ImVec2(end.x - pad, end.y - pad),
                             ImVec2(float(c * kCell) / w, float(r * kCell) / h), ImVec2(float((c + 1) * kCell) / w, float((r + 1) * kCell) / h));
            }
        }
        ImGui::Dummy(ImVec2(size, size));
    }

    // Name, bonuses, and its story (if it has one), in a tooltip.
    void ItemTooltip(std::uint8_t id) {
        const realms::ItemDef* item = realms::Item(id);
        if (!item || !ImGui::BeginTooltip()) return;
        ImGui::TextColored(RarityColor(*item), "%s", item->name);
        ImGui::TextUnformatted(realms::ItemBonuses(*item).c_str());
        if (const char* lore = realms::ItemLore(id)) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
            ImGui::TextDisabled("%s", lore);
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTooltip();
    }

    void InventoryTab(float k) {
        m_newLoot = false;
        const bool locked = m_myBattle != 0;
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.35f, 1.0f), "Gold: %u", m_gear.gold);
        ImGui::SameLine();
        ImGui::TextDisabled(locked ? "     In a battle: gear can't be changed until it's over." : "     Skeletons drop gold often, and gear now and then.");
        // materials for the smith, and the tools owned
        for (int m = 0; m < int(realms::Mat::Count); ++m) {
            if (m) ImGui::SameLine();
            ImGui::TextColored(m_gear.mats[m] ? ImVec4(0.75f, 0.92f, 0.7f, 1.0f) : ImVec4(0.5f, 0.54f, 0.62f, 1.0f), "%s %d   ", realms::MatName(realms::Mat(m)), int(m_gear.mats[m]));
        }
        std::string tools;
        for (int t = 0; t < int(realms::Tool::Count); ++t)
            if (m_gear.Has(realms::Tool(t))) tools += std::string(tools.empty() ? "" : ", ") + realms::ToolName(realms::Tool(t));
        ImGui::TextDisabled("Tools: %s", tools.empty() ? "none yet (the smith in town makes them)" : tools.c_str());
        // --- worn: the hero in the middle, wearing it all, with the slots round them ---
        const float topH = 456 * k, gap = ImGui::GetStyle().ItemSpacing.x;
        const float sideW = 232 * k, dollW = ImGui::GetContentRegionAvail().x - 2 * (sideW + gap);
        const auto slotCard = [&](realms::ItemSlot slot, float h) {
            const int s_ = int(slot);
            ImGui::PushID(100 + s_);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * k, 5 * k));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * k, 1 * k));
            ImGui::BeginChild("slot", ImVec2(sideW, h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
            ItemIcon(m_gear.equipped[s_], h - 10 * k);
            ImGui::SameLine(0.0f, 8 * k);
            ImGui::BeginGroup();
            ImGui::Dummy(ImVec2(1, std::max(0.0f, (h - 10 * k) * 0.5f - ImGui::GetTextLineHeight() - 2 * k)));
            ImGui::TextDisabled("%s", realms::SlotName(slot));
            if (const realms::ItemDef* item = realms::Item(m_gear.equipped[s_])) {
                ImGui::TextColored(RarityColor(*item), "%s", item->name);
                ImGui::EndGroup();
                if (ImGui::IsWindowHovered()) ItemTooltip(m_gear.equipped[s_]);
                ImGui::SetCursorPos(ImVec2(sideW - 34 * k, 6 * k));
                ImGui::BeginDisabled(locked || int(m_gear.bag.size()) >= realms::kBagMax);
                if (ImGui::SmallButton("x")) SendItem(realms::ItemAction::Unequip, std::size_t(s_));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Take off (back into the bag)");
                ImGui::EndDisabled();
            } else {
                ImGui::TextColored(ImVec4(0.42f, 0.45f, 0.52f, 1.0f), "-");
                ImGui::EndGroup();
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            ImGui::PopID();
        };
        using S = realms::ItemSlot;
        static const S left[] = {S::Head, S::Amulet, S::Chest, S::Arms, S::Belt, S::Legs};
        static const S right[] = {S::MainHand, S::OffHand, S::RingRight, S::RingLeft, S::Feet};
        const float hl = (topH - gap * 5) / 6.0f, hr = (topH - gap * 4) / 5.0f;
        ImGui::BeginGroup();
        for (S slot : left) slotCard(slot, hl);
        ImGui::EndGroup();
        ImGui::SameLine();
        // the hero: drawn off-screen this frame (OnRender), shown here; drag to turn them
        m_dollShown = true;
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const glm::ivec2 out = ember::Renderer::OutputSize();
            const float screenAspect = float(out.x) / float(std::max(out.y, 1)), panelAspect = dollW / topH;
            const float fx = std::min(1.0f, panelAspect / screenAspect) * 0.5f;
            if (const unsigned tex = ember::Renderer::CaptureTexture())
                ImGui::Image(ImTextureID(std::uintptr_t(tex)), ImVec2(dollW, topH), ImVec2(0.5f - fx, 1.0f), ImVec2(0.5f + fx, 0.0f));
            else
                ImGui::Dummy(ImVec2(dollW, topH));
            ImGui::SetCursorScreenPos(at);
            ImGui::InvisibleButton("##doll", ImVec2(dollW, topH));
            if (ImGui::IsItemActive() && m_doll) m_doll->Turn(ImGui::GetIO().MouseDelta.x * 0.012f);
            ImGui::GetWindowDrawList()->AddRect(at, ImVec2(at.x + dollW, at.y + topH), IM_COL32(255, 210, 120, 60), 6 * k);
            ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + 10 * k, at.y + topH - 24 * k), IM_COL32(220, 210, 190, 140), "drag to turn");
        }
        ImGui::SameLine();
        ImGui::BeginGroup();
        for (S slot : right) slotCard(slot, hr);
        ImGui::EndGroup();
        // --- the bag: cards, two to a row ---
        ImGui::SeparatorText(std::format("Bag  {} / {}", m_gear.bag.size(), realms::kBagMax).c_str());
        ImGui::BeginChild("bag", ImVec2(0, 0), false);
        if (m_gear.bag.empty()) ImGui::TextDisabled("Nothing here yet.");
        const float cardW = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        for (std::size_t i = 0; i < m_gear.bag.size(); ++i) {
            const realms::ItemDef* item = realms::Item(m_gear.bag[i]);
            if (!item) continue;
            if (i % 2) ImGui::SameLine();
            ImGui::PushID(int(200 + i));
            ImGui::BeginChild("item", ImVec2(cardW, 146 * k), true, ImGuiWindowFlags_NoScrollbar);
            ItemIcon(m_gear.bag[i], 92 * k);
            if (ImGui::IsItemHovered()) ItemTooltip(m_gear.bag[i]);
            ImGui::SameLine(0.0f, 10 * k);
            ImGui::BeginGroup();
            ImGui::TextColored(RarityColor(*item), "%s", item->name);
            ImGui::SameLine();
            ImGui::TextDisabled("%s%s", item->slot == realms::ItemSlot::Ring ? "Ring" : realms::SlotName(item->slot), item->rarity == realms::Rarity::Rare ? "  -  smith-made" : item->rarity == realms::Rarity::Uncommon ? "  -  uncommon" : "");
            ImGui::TextDisabled("%s", realms::ItemBonuses(*item).c_str());
            CompareLine(*item);
            ImGui::BeginDisabled(locked);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.12f, 1.0f));
            if (ImGui::SmallButton("Equip")) SendItem(realms::ItemAction::Equip, i);
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("Sell for {} g", realms::SellPrice(item->value, Cha())).c_str())) SendItem(realms::ItemAction::Sell, i);
            ImGui::EndDisabled();
            ImGui::EndGroup();
            ImGui::EndChild();
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    void MapTab(float k) {
        int seen = 0;
        for (std::uint8_t d : m_discovered) seen += d;
        ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.7f, 1.0f), "%s", realms::RegionName(m_region, m_realm));
        ImGui::SameLine();
        ImGui::TextDisabled("     %d%% of the valley discovered. The rest is hidden until you walk there.", m_discovered.empty() ? 0 : seen * 100 / int(m_discovered.size()));
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const glm::vec2 lo = m_zone.Min(), hi = m_zone.Max();
        const float size = std::min(avail.x, (avail.y - 34 * k) * std::max(hi.x - lo.x, hi.y - lo.y) / (hi.y - lo.y));
        const ImVec2 p = ImGui::GetCursorScreenPos(), origin(p.x + (avail.x - size) * 0.5f, p.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(origin, ImVec2(origin.x + size, origin.y + MapHeightFor(size)), true);
        DrawMap(dl, origin, size, k, true);
        dl->PopClipRect();
        ImGui::Dummy(ImVec2(avail.x, MapHeightFor(size) + 4 * k));
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "arrow");
        ImGui::SameLine();
        ImGui::TextDisabled("you     ");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.98f, 0.98f, 0.98f, 1.0f), "white");
        ImGui::SameLine();
        ImGui::TextDisabled("players     ");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.95f, 0.3f, 0.25f, 1.0f), "red");
        ImGui::SameLine();
        ImGui::TextDisabled("skeletons     ");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "ring");
        ImGui::SameLine();
        ImGui::TextDisabled("a battle you can walk into");
    }

    void HelpTab() {
        const auto section = [](const char* title, std::initializer_list<std::pair<const char*, const char*>> lines) {
            ImGui::SeparatorText(title);
            if (ImGui::BeginTable(title, 2, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch, 3.2f);
                for (const auto& [key, what] : lines) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.4f, 1.0f), "%s", key);
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", what);
                }
                ImGui::EndTable();
            }
        };
        section("In the world", {{"W A S D", "Walk (hold Shift to run)."},
                                 {"Q / E, right-drag", "Turn the view. The mouse wheel zooms."},
                                 {"Enter  or  /", "Chat to everyone. /p party, /w name whisper, /r reply, /who, /help for the rest."},
                                 {"F", "Drink a potion (+60 Health). You carry up to 5; the inn sells them."},
                                 {"F at a door", "Go inside the Inn (sleep, potions) or the Smithy (tools, weapons, armor). Esc to leave."},
                                 {"F at a resource", "Chop trees, quarry rocks, mine iron veins (needs a pickaxe), pick herbs. They sparkle, and grow back."},
                                 {"C  I  Tab  O  H", "Character, Inventory, Map, Social (who's here, your party), Help."},
                                 {"/invite name", "Ask a hero into your party (up to 5). Y / N answers an invitation. A party sees each other on the map and earns +10% experience from battles won together."},
                                 {"F at the quest-giver", "Mayor Odrin (Hearthmoor) and Warden Hesk (Ashgrove) have quests: a gold ! over them means work to take, a ? a quest to hand in."},
                                 {"J", "Your quests. The ones you carry show under the small map."},
                                 {"P", "Settings: full screen, shadows, text size, sound and music, name tags, tips."},
                                 {"Esc", "Back to your heroes (Log out from there)."},
                                 {"M", "Show or hide the small map."}});
        section("In a battle", {{"1  2  3", "Your class's abilities (from levels 2, 4 and 7): each is your action for the turn, then rests a few turns. Press C to read them."},
                                {"Click a blue tile", "Move there (once a turn)."},
                                {"Click a red enemy", "Attack it (once a turn). Arrows and spells need a clear line."},
                                {"F", "Drink a potion: +60 Health (it takes your action)."},
                                {"Space", "End your turn, then point and click the way to face (Space again: face the nearest enemy)."},
                                {"R", "Escape, when you stand on a green tile at the rim of the field."},
                                {"Dice", "Attacks roll a d20 + to-hit against Armor Class. +2 from the side, +1 a step higher, from behind roll twice. 20 = critical (double), 1 = miss."},
                                {"Opportunity", "Walking out of the tile right in front of an enemy lets it strike you first (once a round). Watch which way they face - and choose yours."}});
        section("Good to know", {{"Damage", "+10% per step of higher ground, +15% from the side, +25% from behind."},
                                 {"Health", "Wounds stay after a battle. Nothing heals by itself: sleep at the inn or drink potions. A new level heals you fully."},
                                 {"Defeat", "If your side falls you wake at the inn's door, badly hurt. Falling in battle costs 15% of a level's experience (never the level)."},
                                 {"Abilities", "STR, DEX, CON, INT, WIS, CHA: bought when the hero is made, +2 to share at levels 4, 8, 12, 16 and 19 (Character, C)."},
                                 {"Day and night", "A day passes every 40 minutes (the clock is on the small map). From 8 pm to 5 am skeletons are a level tougher, see further, and drop more."},
                                 {"The Crypt", "An arch in the Old Keep leads down to another map: three halls of skeletons, then the Bone King. Fell him to open his hoard; the crystal beyond carries you home. Lose, and you wake at the inn."},
                                 {"The Rootdeep", "In the Darkwood, an arch in the Witch's Hollow leads down: five halls of skeletons (levels 6 to 9), then the Hollow Witch (level 10). Her hoard holds twice the gold and two pieces of gear."},
                                 {"Elites", "A golden skeleton champion leads some bands: far tougher, triple experience, and it may drop an Ember Core."},
                                 {"Crafting", "The smith makes gear from wood, stone, iron, and the bones and Ember Cores skeletons drop. The innkeeper brews potions from herbs."},
                                 {"Joining", "Walk into a glowing dome to join that battle (5 heroes at most)."},
                                 {"Growing", "Battles won give experience, gold and sometimes gear. Camps further from town are tougher and pay better."}});
    }

    // What the last battle dropped, under the "Victory!" banner.
    void DrawLoot(ImDrawList* dl, float k) {
        m_lootTime += ImGui::GetIO().DeltaTime;
        if (m_loot.empty() || m_lootTime > 7.0f) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float fade = std::clamp((7.0f - m_lootTime) / 0.8f, 0.0f, 1.0f);
        float y = screen.y * 0.16f + 96.0f * k;
        for (std::size_t i = 0; i < m_loot.size(); ++i) {
            const float appear = std::clamp((m_lootTime - 0.5f - float(i) * 0.25f) / 0.3f, 0.0f, 1.0f); // one line after another
            if (appear <= 0.0f) break;
            const float size = 26.0f * k;
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, m_loot[i].text.c_str());
            const ImU32 col = (m_loot[i].color & 0x00FFFFFF) | (ImU32(255.0f * appear * fade) << 24);
            const ImVec2 p((screen.x - ts.x) * 0.5f, y);
            dl->AddText(m_fontSmall, size, ImVec2(p.x + 2, p.y + 2), IM_COL32(0, 0, 0, int(190 * appear * fade)), m_loot[i].text.c_str());
            dl->AddText(m_fontSmall, size, p, col, m_loot[i].text.c_str());
            y += ts.y + 4.0f * k;
        }
    }

    // The battle screen's interface: who acts next, whose turn it is, and on ours, what we can do.
    void DrawBattleHud(ImDrawList* dl, float k) {
        if (m_fight.id != m_arenaBattle || !m_fight.hasTurn) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        if (m_callout.tile >= 0 && (m_callout.age += ImGui::GetIO().DeltaTime) < 1.8f) { // "Fireball!" over the caster
            const glm::vec2 at = m_arena->ScreenOf(m_callout.tile, glm::vec2(screen.x, screen.y), 2.6f + m_callout.age * 0.4f);
            const std::string text = m_callout.text + "!";
            const float size = 34.0f * k;
            const ImVec2 ts = m_fontTitle->CalcTextSizeA(size, FLT_MAX, 0, text.c_str());
            const int alpha = int(255.0f * std::clamp(1.8f - m_callout.age, 0.0f, 1.0f));
            ShadowText(dl, m_fontTitle, size, ImVec2(at.x - ts.x * 0.5f, at.y - ts.y), IM_COL32(200, 150, 255, alpha), text);
        }
        const bool mine = m_fight.MyTurn(m_myId);
        // turn order along the top
        const int n = std::min<int>(int(m_fight.order.size()), 9);
        const float cw = 104.0f * k, ch = 40.0f * k, gap = 6.0f * k;
        float x = (screen.x - (float(n) * (cw + gap) + cw * 0.25f)) * 0.5f;
        const float y = 14.0f * k;
        for (int i = 0; i < n; ++i) {
            const realms::UnitKey key = m_fight.order[std::size_t(i)];
            const bool first = i == 0, hero = key.side == realms::kHeroes, me = hero && key.id == m_myId;
            const float w = first ? cw * 1.25f : cw, h = first ? ch * 1.2f : ch;
            const ImVec2 p0(x, y), p1(x + w, y + h);
            dl->AddRectFilled(p0, p1, hero ? IM_COL32(28, 52, 96, 225) : IM_COL32(96, 30, 26, 225), 8.0f * k);
            dl->AddRect(p0, p1, first ? IM_COL32(255, 200, 90, 255) : me ? IM_COL32(150, 200, 255, 220) : IM_COL32(0, 0, 0, 120), 8.0f * k, 0,
                        (first ? 3.0f : 1.5f) * k);
            const std::string name = UnitName(key);
            const float size = (first ? 21.0f : 17.0f) * k;
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, name.c_str());
            dl->PushClipRect(p0, p1, true);
            dl->AddText(m_fontSmall, size, ImVec2(x + std::max(4.0f * k, (w - ts.x) * 0.5f), y + (h - ts.y) * 0.5f),
                        me ? IM_COL32(255, 225, 140, 255) : IM_COL32(240, 240, 245, 255), name.c_str());
            dl->PopClipRect();
            x += w + gap;
        }
        // whose turn
        const std::string who = mine ? "Your turn" : std::format("{}'s turn", UnitName(m_fight.turn));
        const float ws = (mine ? 34.0f : 24.0f) * k * (mine ? 1.0f + 0.25f * std::max(0.0f, 1.0f - m_turnFlash * 2.5f) : 1.0f);
        const ImVec2 wts = m_fontSmall->CalcTextSizeA(ws, FLT_MAX, 0, who.c_str());
        ShadowText(dl, m_fontSmall, ws, ImVec2((screen.x - wts.x) * 0.5f, y + ch * 1.2f + 10 * k),
                   mine ? IM_COL32(255, 220, 120, 255) : IM_COL32(235, 235, 240, 220), who);
        if (m_fight.turn.side == realms::kHeroes) { // the turn clock
            const float bw = 220.0f * k, frac = std::clamp(m_fight.turnLeft / realms::kTurnSeconds, 0.0f, 1.0f);
            const ImVec2 b0((screen.x - bw) * 0.5f, y + ch * 1.2f + 16 * k + wts.y), b1(b0.x + bw, b0.y + 6 * k);
            dl->AddRectFilled(b0, b1, IM_COL32(0, 0, 0, 140), 3.0f * k);
            dl->AddRectFilled(b0, ImVec2(b0.x + bw * frac, b1.y), frac < 0.25f ? IM_COL32(255, 90, 70, 255) : IM_COL32(240, 190, 80, 255), 3.0f * k);
        }
        // our own fighter, bottom left
        const int self = m_fight.Self(m_myId);
        if (self < 0) return;
        const realms::BattleUnit& me = m_fight.units[std::size_t(self)];
        const realms::UnitStats st = me.Stats();
        {
            const ImVec2 p0(20 * k, screen.y - 150 * k), p1(p0.x + 300 * k, screen.y - 56 * k);
            dl->AddRectFilled(p0, p1, IM_COL32(18, 22, 34, 215), 10.0f * k);
            ShadowText(dl, m_fontSmall, 22.0f * k, ImVec2(p0.x + 14 * k, p0.y + 8 * k), IM_COL32(255, 225, 150, 255),
                       std::format("{}  (Lv {} {})", m_name, me.level, realms::ClassName(realms::CharacterClass(me.kind))));
            const float frac = std::clamp(float(me.hp) / float(std::max<int>(1, me.maxHp)), 0.0f, 1.0f);
            const ImVec2 b0(p0.x + 14 * k, p0.y + 38 * k), b1(p1.x - 14 * k, p0.y + 54 * k);
            dl->AddRectFilled(b0, b1, IM_COL32(60, 20, 20, 255), 5.0f * k);
            dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * frac, b1.y), frac > 0.35f ? IM_COL32(90, 200, 90, 255) : IM_COL32(230, 80, 60, 255), 5.0f * k);
            ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2(b0.x + 6 * k, b0.y - 1 * k), IM_COL32(255, 255, 255, 240), std::format("{} / {} HP", me.hp, me.maxHp));
            ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2(p0.x + 14 * k, p0.y + 62 * k), IM_COL32(215, 220, 230, 230),
                       std::format("PAtk {} MAtk {}  PDef {} MDef {}  Spd {}", st.physAttack, st.magicAttack, st.physDefense, st.magicDefense, st.speed));
        }
        if (!me.alive) {
            const char* down = "You are down. Your allies fight on...";
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(24.0f * k, FLT_MAX, 0, down);
            ShadowText(dl, m_fontSmall, 24.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y - 90 * k), IM_COL32(255, 150, 130, 255), down);
            return;
        }
        if (!mine || (m_autopilot && !m_pickTest)) return;
        // what we can do, bottom centre
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - 22 * k), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f * k);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f * k);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16 * k, 9 * k));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(18, 22, 34, 225));
        ImGui::PushFont(m_fontSmall);
        if (ImGui::Begin("##battle-actions", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing)) {
            const char* hint = !m_fight.moved && !m_fight.acted ? "Click a blue tile to move, or a red-marked enemy to attack."
                               : !m_fight.moved                 ? "You can still move (blue tiles)."
                               : !m_fight.acted                 ? "You can still attack a red-marked enemy, or drink a potion."
                                                                : "Ending your turn...";
            ImGui::TextUnformatted(m_hoverInfo.empty() ? hint : m_hoverInfo.c_str());
            for (int slot = 0; slot < realms::kSkillSlots; ++slot) { // the class's abilities
                const realms::SkillDef& sk = realms::ClassSkill(realms::CharacterClass(me.kind), slot);
                const bool open = realms::SkillUnlocked(me, slot), resting = me.cool[std::size_t(slot)] > 0;
                const std::string label = !open ? std::format("{}  (level {})", sk.name, sk.level)
                                        : resting ? std::format("{}  ({} turn{})", sk.name, me.cool[std::size_t(slot)], me.cool[std::size_t(slot)] == 1 ? "" : "s")
                                                  : std::format("{}  [{}]", sk.name, slot + 1);
                if (slot) ImGui::SameLine();
                const bool aiming = m_skillAim == slot;
                if (aiming) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
                else if (open && !resting) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.2f, 0.5f, 1.0f));
                ImGui::BeginDisabled(!open || resting || m_fight.acted || m_facing);
                if (ImGui::Button(label.c_str())) m_wantSkill = slot;
                ImGui::EndDisabled();
                if (aiming || (open && !resting)) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s\nRests %d turns after use.", sk.text, int(sk.cooldown));
            }
            ImGui::BeginDisabled(m_fight.acted || me.potions == 0 || me.hp >= me.maxHp || m_facing);
            if (ImGui::Button(std::format("Potion +{} ({} left)  [F]", realms::kPotionHeal, me.potions).c_str())) m_wantPotion = true;
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (realms::rules::IsRim(m_fight.field, me.i, me.j) && !m_facing) {
                if (ImGui::Button("Escape  [R]")) m_wantEscape = true;
                if (ImGui::IsItemHovered()) {
                    const int self = m_fight.Self(m_myId);
                    const auto provokes = self >= 0 ? realms::rules::PathProvokes(m_fight.field, m_fight.units, self, {-1}) : std::vector<realms::rules::Provoke>{};
                    ImGui::SetTooltip(provokes.empty() ? "Leave the battle over the edge of the field." : "Leave the battle - but the enemy in front of you gets an opportunity attack first.");
                }
                ImGui::SameLine();
            }
            if (ImGui::Button(m_facing ? "Face the nearest enemy  [Space]" : "End turn  [Space]")) m_wantEndTurn = true;
        }
        ImGui::End();
        ImGui::PopFont();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(3);
    }

    // ------------------------------------------------------------------------------------------
    // Settings (the Settings tab, P; and a button on the login screen), kept in settings.json "options".
    // ------------------------------------------------------------------------------------------
    struct Options {
        bool fullscreen = false, vsync = true, shadows = true, nameTags = true, tips = true;
        float uiScale = 1.0f;                                         // on top of the size that suits the window
        float master = 1.0f, music = 0.8f, ambience = 0.8f;           // volumes, 0 to 1
    };

    void ApplyOptions() {
        GetWindow().SetFullscreen(m_opt.fullscreen);
        GetWindow().SetVSync(m_opt.vsync);
        Audio::SetMasterVolume(m_opt.master);
        realms::client::g_shadows = m_opt.shadows;
        realms::client::g_musicVolume = m_opt.music;
        m_world.environment.shadows = m_opt.shadows;
    }

    void LoadOptions() {
        if (!m_settings.is_object() || !m_settings.contains("options") || !m_settings["options"].is_object()) return;
        const json& o = m_settings["options"];
        m_opt.fullscreen = o.value("fullscreen", m_opt.fullscreen);
        m_opt.vsync = o.value("vsync", m_opt.vsync);
        m_opt.shadows = o.value("shadows", m_opt.shadows);
        m_opt.nameTags = o.value("nameTags", m_opt.nameTags);
        m_opt.tips = o.value("tips", m_opt.tips);
        m_opt.uiScale = std::clamp(o.value("uiScale", m_opt.uiScale), 0.7f, 1.5f);
        m_opt.master = std::clamp(o.value("master", m_opt.master), 0.0f, 1.0f);
        m_opt.music = std::clamp(o.value("music", m_opt.music), 0.0f, 1.0f);
        m_opt.ambience = std::clamp(o.value("ambience", m_opt.ambience), 0.0f, 1.0f);
        if (m_settings.contains("tipsSeen") && m_settings["tipsSeen"].is_array())
            for (const json& t : m_settings["tipsSeen"])
                if (t.is_string()) m_tipsSeen.insert(t.get<std::string>());
    }

    void StoreOptions() {
        if (!m_settings.is_object()) m_settings = json::object();
        m_settings["options"] = {{"fullscreen", m_opt.fullscreen}, {"vsync", m_opt.vsync}, {"shadows", m_opt.shadows}, {"nameTags", m_opt.nameTags},
                                 {"tips", m_opt.tips}, {"uiScale", m_opt.uiScale}, {"master", m_opt.master}, {"music", m_opt.music}, {"ambience", m_opt.ambience}};
        m_settings["tipsSeen"] = std::vector<std::string>(m_tipsSeen.begin(), m_tipsSeen.end());
    }

    void SettingsTab(float k) {
        bool changed = false;
        const auto heading = [this](const char* text) {
            ImGui::Spacing();
            ImGui::PushFont(m_fontBody);
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.55f, 1.0f), "%s", text);
            ImGui::PopFont();
            ImGui::Separator();
        };
        ImGui::PushItemWidth(320 * k);
        heading("Display");
        changed |= ImGui::Checkbox("Full screen", &m_opt.fullscreen);
        changed |= ImGui::Checkbox("VSync  (no tearing; off can be smoother on slow screens)", &m_opt.vsync);
        changed |= ImGui::Checkbox("Shadows  (off: faster on older graphics)", &m_opt.shadows);
        int scale = int(std::lround(m_opt.uiScale * 100.0f));
        if (ImGui::SliderInt("Menu and text size", &scale, 70, 150, "%d%%")) m_opt.uiScale = float(scale) / 100.0f, changed = true;
        heading("Sound");
        int master = int(std::lround(m_opt.master * 100.0f)), music = int(std::lround(m_opt.music * 100.0f)), ambience = int(std::lround(m_opt.ambience * 100.0f));
        if (ImGui::SliderInt("Everything", &master, 0, 100, "%d%%")) m_opt.master = float(master) / 100.0f, changed = true;
        if (ImGui::SliderInt("Music", &music, 0, 100, "%d%%")) m_opt.music = float(music) / 100.0f, changed = true;
        if (ImGui::SliderInt("The world  (wind, birds, the river)", &ambience, 0, 100, "%d%%")) m_opt.ambience = float(ambience) / 100.0f, changed = true;
        heading("Play");
        changed |= ImGui::Checkbox("Names over heroes and skeletons", &m_opt.nameTags);
        changed |= ImGui::Checkbox("Tips for new heroes", &m_opt.tips);
        ImGui::SameLine();
        if (ImGui::SmallButton("Show them all again")) m_tipsSeen.clear(), m_opt.tips = true, changed = true;
        ImGui::PopItemWidth();
        ImGui::Spacing();
        ImGui::TextDisabled("Keys are listed in Help (H). Settings are kept on this computer.");
        if (changed) {
            ApplyOptions();
            StoreOptions();
            SaveSettings();
        }
    }

    // ------------------------------------------------------------------------------------------
    // Tips: a short note the first time something happens (kept in settings.json "tipsSeen").
    // ------------------------------------------------------------------------------------------
    void Tip(const char* id, std::string text) {
        if (!m_opt.tips || m_tipsSeen.contains(id) || m_tipQueued.contains(id)) return;
        m_tipQueued.insert(id);
        m_tips.push_back({id, std::move(text)});
    }

    void WatchForTips() {
        if (m_state != State::Playing || m_noRender) return;
        const bool world = !m_arena && !m_interior && !m_myBattle;
        if (m_clock - m_playingSince > 1.0f) Tip("move", "Walk with W A S D, and hold Shift to run. Q and E (or drag with the right mouse button) turn the view; the wheel zooms.");
        if (world && realms::IsSurface(m_realm) && QuestsWaiting(false) && glm::distance(m_me.pos, m_zone.Giver()) < 60.0f)
            Tip("quest", std::format("{} by the {} has work for you: a gold ! hangs over them. Walk up and press F.", realms::QuestGiver(m_home),
                                     m_home == realms::Realm::Darkwood ? "camp's fire" : m_home == realms::Realm::Sunscar ? "palm well" : "well"));
        if (world)
            for (const auto& [id, mv] : m_monsters)
                if (mv.visible && mv.dying < 0.0f && mv.root.Valid() &&
                    glm::distance(glm::vec2(mv.root.Local().position.x, mv.root.Local().position.z), m_me.pos) < 20.0f) {
                    Tip("skeleton", "Skeletons! Touch one (or let it catch you) and a battle starts where you stand. Two or three are a fair fight alone; bring friends for more.");
                    break;
                }
        if (m_arena && m_fight.MyTurn(m_myId))
            Tip("battle", "Your turn. Click a blue tile to move, a red enemy to attack (hover it first to see your chance), F for a potion, then Space to end the turn and pick a facing. Hitting from the side or behind does more.");
        if (world && m_hp * 2 < m_hpMax)
            Tip("hurt", "Health doesn't come back by itself. Press F to drink a potion, or sleep at the inn on the town square (free).");
        if (m_progress.points > 0 && !m_arena) Tip("level", "A new level! You have a stat point to spend: press C and put it where you like.");
        if (m_newLoot && !m_arena) Tip("loot", "You found something. Press I to see your bag, and Equip what's better (green numbers are better).");
        if (world && realms::IsSurface(m_realm))
            for (std::size_t i = 0; i < m_zone.Nodes().size() && i < m_nodeGone.size(); ++i)
                if (!m_nodeGone[i] && glm::distance(m_me.pos, m_zone.Nodes()[i].pos) < realms::kGatherRange + 2.0f) {
                    Tip("gather", "That sparkle is something to gather: stand by it and press F. The smith makes tools and gear from what you gather.");
                    break;
                }
        if (world && m_realm == realms::Realm::Darkwood) Tip("darkwood", "The Darkwood: its foes are level 5 to 10. Warden Hesk at the camp has quests; the road south takes you home, the road east to the Sunscar.");
        if (world && m_realm == realms::Realm::Sunscar) Tip("sunscar", "The Sunscar: its foes are level 10 to 15. Caravan-master Idris at the well has quests; scorpions sting from two tiles away, and mummies heal on what they take from you.");
        if (world && m_clock - m_playingSince > 150.0f) Tip("chat", "Press Enter to talk to everyone. /invite name asks a hero into your party: you see each other on the map, and win more experience together.");
    }

    void DrawTips(float k) {
        if (m_tips.empty() || m_showSheet || m_talking || m_questLog) return; // (not over a menu: it waits)
        m_tipClock += ImGui::GetIO().DeltaTime;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, 128 * k), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(560 * k, 0));
        ImGui::SetNextWindowBgAlpha(0.88f);
        ImGui::PushFont(m_fontSmall);
        ImGui::Begin("##tip", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.4f, 1.0f), "Tip");
        ImGui::SameLine();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(m_tips.front().text.c_str());
        ImGui::PopTextWrapPos();
        const bool gotIt = ImGui::SmallButton("Got it");
        ImGui::SameLine();
        const bool none = ImGui::SmallButton("No more tips");
        ImGui::End();
        ImGui::PopFont();
        if (gotIt || none || m_tipClock > 16.0f) { // (each stays up a while, then makes room for the next)
            m_tipsSeen.insert(m_tips.front().id);
            m_tips.erase(m_tips.begin());
            m_tipClock = 0.0f;
            if (none) m_opt.tips = false, m_tips.clear();
            StoreOptions();
            SaveSettings();
        }
    }

    void DrawBanner(ImDrawList* dl, float k) {
        if (m_bannerText.empty() || m_bannerTime > 4.0f) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float t = m_bannerTime;
        const float alpha = std::clamp(t / 0.5f, 0.0f, 1.0f) * std::clamp((4.0f - t) / 0.8f, 0.0f, 1.0f);
        const float size = 64.0f * k;
        const ImVec2 ts = m_fontTitle->CalcTextSizeA(size, FLT_MAX, 0, m_bannerText.c_str());
        const float y = screen.y * 0.16f - (1.0f - std::min(1.0f, t / 0.5f)) * 12.0f * k;
        const ImVec2 p((screen.x - ts.x) * 0.5f, y);
        const int a = int(alpha * 255.0f);
        // a soft dark band behind the text, with a thin gold rule under it
        dl->AddRectFilledMultiColor(ImVec2(p.x - 120 * k, y - 10 * k), ImVec2(screen.x * 0.5f, y + ts.y + 10 * k), IM_COL32(0, 0, 0, 0),
                                    IM_COL32(0, 0, 0, a / 3), IM_COL32(0, 0, 0, a / 3), IM_COL32(0, 0, 0, 0));
        dl->AddRectFilledMultiColor(ImVec2(screen.x * 0.5f, y - 10 * k), ImVec2(p.x + ts.x + 120 * k, y + ts.y + 10 * k), IM_COL32(0, 0, 0, a / 3),
                                    IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, a / 3));
        dl->AddText(m_fontTitle, size, ImVec2(p.x + 2, p.y + 3), IM_COL32(0, 0, 0, a * 2 / 3), m_bannerText.c_str());
        dl->AddText(m_fontTitle, size, p, IM_COL32(255, 222, 150, a), m_bannerText.c_str());
        dl->AddLine(ImVec2(screen.x * 0.5f - ts.x * 0.4f, y + ts.y + 6 * k), ImVec2(screen.x * 0.5f + ts.x * 0.4f, y + ts.y + 6 * k),
                    IM_COL32(255, 200, 110, a), 2.0f * k);
    }

    int Cha() const { return m_progress.AbilityMod(realms::Ability::Cha); } // (haggling at the inn and the smith)

    void SendWorld(realms::WorldAction action, int arg = 0) {
        realms::Writer w(Msg::WorldAct);
        w.U8(std::uint8_t(action));
        w.U16(std::uint16_t(arg));
        Send(w, true);
    }

    // A centred prompt near the bottom: "[F]  Go inside: The Sleepy Fox Inn"
    void Prompt(ImDrawList* dl, float k, const std::string& text, ImU32 color = IM_COL32(255, 236, 190, 255)) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const ImVec2 ts = m_fontSmall->CalcTextSizeA(22.0f * k, FLT_MAX, 0, text.c_str());
        const ImVec2 p((screen.x - ts.x) * 0.5f, screen.y * 0.70f);
        dl->AddRectFilled(ImVec2(p.x - 16 * k, p.y - 8 * k), ImVec2(p.x + ts.x + 16 * k, p.y + ts.y + 8 * k), IM_COL32(14, 17, 26, 225), 10.0f * k);
        dl->AddRect(ImVec2(p.x - 16 * k, p.y - 8 * k), ImVec2(p.x + ts.x + 16 * k, p.y + ts.y + 8 * k), IM_COL32(245, 175, 60, 150), 10.0f * k, 0, 1.5f * k);
        dl->AddText(m_fontSmall, 22.0f * k, p, color, text.c_str());
    }

    const char* PlaceName(realms::Place p) const {
        if (p == realms::Place::Shop) return realms::ShopName(m_home);
        if (m_home == realms::Realm::Darkwood) return p == realms::Place::Smith ? "The Thornbrand Forge" : "The Hollow Lantern";
        if (m_home == realms::Realm::Sunscar) return p == realms::Place::Smith ? "The Sunforge" : "The Oasis Rest";
        return p == realms::Place::Smith ? "Ironbrand Smithy" : "The Sleepy Fox Inn";
    }

    // Town buildings and the things to gather: signs, the [F] prompts, and - indoors - the building's menu.
    // Returns true when F was used here (so it doesn't also drink a potion).
    bool DrawInn(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float dt = ImGui::GetIO().DeltaTime;
        const bool keys = !ImGui::GetIO().WantTextInput;
        const bool pressF = keys && Input::WasKeyPressed(SDL_SCANCODE_F);
        bool usedF = false;
        m_gatherWait -= dt;
        const bool valley = m_realm == m_home; // (on the surface: the valley or the Darkwood)
        const bool cryptDoor = realms::IsSurface(m_realm); // (on the surface: its dungeon's door)
        const realms::Realm below = realms::Below(m_home);
        const std::string boss = realms::BossName(below), home = realms::RealmName(m_home);
        const auto roadSign = [this](realms::Realm to) {
            return to == realms::Realm::Valley ? "The road home to the valley" : to == realms::Realm::Sunscar ? "The road to the Sunscar"
                 : m_home == realms::Realm::Sunscar ? "The road back to the Darkwood" : "The road to the Darkwood";
        };
        if (m_place == realms::Place::World && m_placeWant == realms::Place::World && !m_realmPending) {
            glm::mat4 view, proj;
            glm::vec3 eye;
            if (m_world.CameraMatrices(GetWindow().AspectRatio(), view, proj, eye))
                for (int which = 0; which < 5 + int(m_zone.Ways().size()); ++which) { // a sign over each place (inn, smith, crypt, shop, then each road)
                    if (which == 3) continue; // (the roads come after the shop)
                    const realms::Zone::Way* way = which >= 5 ? &m_zone.Ways()[std::size_t(which - 5)] : nullptr;
                    if (!valley && which != 2) continue;
                    if (which == 2 && !cryptDoor && valley) continue;
                    const realms::Place place = which == 1 ? realms::Place::Smith : which == 4 ? realms::Place::Shop : realms::Place::Inn;
                    const glm::vec2 at = way ? way->pos : which == 2 ? m_zone.Gate() : m_zone.Building(place);
                    if (glm::distance(at, m_me.pos) > 60.0f) continue;
                    const glm::vec4 clip = proj * view * glm::vec4(at.x, which == 2 || way ? 5.2f : 7.4f, at.y, 1.0f);
                    if (clip.w <= 0.0f) continue;
                    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                    const std::string upSign = "Stairs up to " + home;
                    const char* sign = way ? roadSign(way->to) : which == 2 ? (valley ? realms::RealmName(below) : upSign.c_str()) : PlaceName(place);
                    const ImVec2 ts = m_fontSmall->CalcTextSizeA(20.0f * k, FLT_MAX, 0, sign);
                    const ImVec2 p((ndc.x * 0.5f + 0.5f) * screen.x - ts.x * 0.5f, (0.5f - ndc.y * 0.5f) * screen.y - ts.y);
                    dl->AddRectFilled(ImVec2(p.x - 10 * k, p.y - 4 * k), ImVec2(p.x + ts.x + 10 * k, p.y + ts.y + 4 * k), IM_COL32(60, 34, 12, 215), 8.0f * k);
                    dl->AddRect(ImVec2(p.x - 10 * k, p.y - 4 * k), ImVec2(p.x + ts.x + 10 * k, p.y + ts.y + 4 * k), IM_COL32(255, 205, 120, 200), 8.0f * k, 0, 1.5f * k);
                    dl->AddText(m_fontSmall, 20.0f * k, p, IM_COL32(255, 226, 160, 255), sign);
                }
            if (valley && m_world.CameraMatrices(GetWindow().AspectRatio(), view, proj, eye) && glm::distance(m_zone.Giver(), m_me.pos) < 50.0f) {
                // the quest-giver's name, and a mark over them: ! a quest to take, ? one to hand in
                const glm::vec2 at = m_zone.Giver();
                const glm::vec4 clip = proj * view * glm::vec4(at.x, 2.4f, at.y, 1.0f);
                if (clip.w > 0.0f) {
                    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                    const ImVec2 c((ndc.x * 0.5f + 0.5f) * screen.x, (0.5f - ndc.y * 0.5f) * screen.y);
                    const char* name = realms::QuestGiver(m_home);
                    const ImVec2 ts = m_fontSmall->CalcTextSizeA(19.0f * k, FLT_MAX, 0, name);
                    dl->AddRectFilled(ImVec2(c.x - ts.x * 0.5f - 6, c.y - ts.y - 2), ImVec2(c.x + ts.x * 0.5f + 6, c.y + 2), IM_COL32(0, 0, 0, 120), 6.0f);
                    dl->AddText(m_fontSmall, 19.0f * k, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y), IM_COL32(255, 220, 120, 255), name);
                    const char* mark = QuestsWaiting(true) ? "?" : QuestsWaiting(false) ? "!" : nullptr;
                    if (mark) {
                        const float size = (46.0f + 5.0f * std::sin(m_clock * 4.0f)) * k;
                        const ImVec2 ms = m_fontTitle->CalcTextSizeA(size, FLT_MAX, 0, mark);
                        ShadowText(dl, m_fontTitle, size, ImVec2(c.x - ms.x * 0.5f, c.y - ts.y - ms.y - 2 * k), IM_COL32(255, 205, 60, 255), mark);
                    }
                }
            }
            if (!m_myBattle) {
                // a door to go through?
                realms::Place door = realms::Place::World;
                float best = realms::kDoorRange - 0.3f;
                for (realms::Place place : {realms::Place::Inn, realms::Place::Smith, realms::Place::Shop})
                    if (const float d = glm::distance(m_me.pos, m_zone.Door(place)); d < best) best = d, door = place;
                if (!valley) door = realms::Place::World;
                // or something to gather?
                int node = -1;
                float nodeD = realms::kGatherRange;
                for (std::size_t i = 0; i < m_zone.Nodes().size() && i < m_nodeGone.size(); ++i)
                    if (!m_nodeGone[i])
                        if (const float d = glm::distance(m_me.pos, m_zone.Nodes()[i].pos); d < nodeD) nodeD = d, node = int(i);
                const float gate = cryptDoor || !valley ? glm::distance(m_me.pos, m_zone.Gate()) : 99.0f;
                const realms::Zone::Way* nearWay = valley ? m_zone.WayNear(m_me.pos, realms::kGateRange + 0.6f) : nullptr;
                const float road = nearWay ? glm::distance(m_me.pos, nearWay->pos) : 99.0f;
                const float toChest = valley ? 99.0f : glm::distance(m_me.pos, m_zone.Chest()), toCrystal = valley ? 99.0f : glm::distance(m_me.pos, m_zone.Crystal());
                const float reach = realms::kGateRange - 0.4f;
                if (!valley && toChest < reach && toChest <= toCrystal) { // the Bone King's hoard
                    if (m_chestKey) {
                        Prompt(dl, k, std::format("[F]   Open {}'s hoard", boss));
                        if ((pressF || m_autopilot) && m_gatherWait <= 0.0f) SendWorld(realms::WorldAction::OpenChest), m_gatherWait = 1.5f;
                    } else {
                        Prompt(dl, k, std::format("The hoard is sealed until you fell {}", boss), IM_COL32(255, 170, 150, 255));
                    }
                    usedF = pressF;
                } else if (!valley && (toCrystal < reach || gate < reach)) { // the way home
                    Prompt(dl, k, toCrystal < reach ? std::format("[F]   Touch the crystal: return to {}", home) : std::format("[F]   Climb the stairs back to {}", home));
                    if ((pressF || (m_cryptTest && toCrystal < reach && !m_chestKey)) && m_gatherWait <= 0.0f) SendWorld(realms::WorldAction::Ascend), m_gatherWait = 2.0f;
                    usedF = pressF;
                } else if (valley && road < reach + 1.0f) { // the road out: over to the other zone (its own server)
                    const realms::Realm to = nearWay->to;
                    Prompt(dl, k, to == realms::Realm::Valley ? "[F]   Take the road home to the valley"
                                  : to == realms::Realm::Sunscar ? "[F]   Take the road east into the Sunscar   (monsters level 10 to 15)"
                                  : m_home == realms::Realm::Sunscar ? "[F]   Take the road back into the Darkwood"
                                                                     : "[F]   Take the road into the Darkwood   (monsters level 5 to 10)");
                    if ((pressF || (m_travelTest && m_travelHops < 1)) && m_gatherWait <= 0.0f) SendWorld(realms::WorldAction::Travel), m_gatherWait = 3.0f;
                    usedF = pressF;
                } else if (valley && gate < reach) {
                    Prompt(dl, k, below == realms::Realm::Rootdeep ? "[F]   Go down into the Rootdeep   (deadly: level 7 and up, bring friends)"
                                  : below == realms::Realm::Tomb  ? "[F]   Enter the Buried Tomb   (deadly: level 12 and up, bring friends)"
                                                                   : "[F]   Go down into the Sunken Crypt   (dangerous: level 3 and up, bring friends)");
                    if ((pressF || (m_cryptTest && !m_cryptDone)) && m_gatherWait <= 0.0f) SendWorld(realms::WorldAction::Descend), m_gatherWait = 2.0f;
                    usedF = pressF;
                } else if (valley && glm::distance(m_me.pos, m_zone.Giver()) < realms::kGiverRange) { // the quest-giver
                    if (!m_talking) Prompt(dl, k, std::format("[F]   Talk to {}", realms::QuestGiver(m_home)));
                    if ((pressF && !m_talking) || (m_questTest && !m_talking && (m_questTalks < 1 || QuestsWaiting(true)))) m_talking = true, m_questLog = false, usedF = true, ++m_questTalks;
                } else if (valley && door != realms::Place::World) {
                    Prompt(dl, k, std::format("[F]   Go inside: {}", PlaceName(door)));
                    const bool hurt = m_autopilot && door == realms::Place::Inn && m_hp < m_hpMax && (m_enterWait -= dt) <= 0.0f; // test mode: sleep it off
                    if (pressF || hurt || (m_enterTest == int(door) && (m_enterWait -= dt) <= 0.0f)) SendWorld(realms::WorldAction::Enter, int(door)), usedF = true, m_enterWait = 3.0f;
                } else if (node >= 0) {
                    const realms::NodeKind kind = m_zone.Nodes()[std::size_t(node)].kind;
                    const int yield = realms::GatherYield(m_gear, kind);
                    if (yield == 0) {
                        Prompt(dl, k, std::format("{}: you need a pickaxe (the smith in town makes them)", realms::NodeName(kind)), IM_COL32(255, 170, 150, 255));
                    } else {
                        Prompt(dl, k, std::format("[F]   {}: {}  (+{} {})", realms::NodeVerb(kind), realms::NodeName(kind), yield, realms::MatName(realms::NodeGives(kind))));
                        if ((pressF || m_autopilot) && m_gatherWait <= 0.0f) {
                            SendWorld(realms::WorldAction::Gather, node);
                            m_gatherWait = 0.9f;
                            if (auto me = m_avatars.find(m_myId); me != m_avatars.end() && me->second.model.Valid()) { // a swing of the arm
                                realms::client::PlayOnce(me->second.model, kind == realms::NodeKind::Herb ? "PickUp" : "1H_Melee_Attack_Chop");
                                me->second.cheer = 0.9f;
                            }
                        }
                    }
                    usedF = pressF;
                }
            }
        } else if (m_place != realms::Place::World && m_placeFadeDir == 0) {
            DrawInside(k, keys);
            usedF = pressF;
        }
        if (m_sleep > 0.0f) { // the night passes: the screen dims, we wake up healed
            m_sleep += dt;
            if (!m_slept && m_sleep > 0.9f) m_slept = true, SendWorld(realms::WorldAction::Rest);
            const float a = std::clamp(m_sleep < 0.9f ? m_sleep / 0.7f : (2.3f - m_sleep) / 0.8f, 0.0f, 1.0f);
            ImDrawList* top = ImGui::GetForegroundDrawList();
            top->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(6, 8, 20, int(a * 245)));
            const char* zz = m_sleep < 1.3f ? "Z z z ..." : "Good morning!";
            const ImVec2 ts = m_fontTitle->CalcTextSizeA(64.0f * k, FLT_MAX, 0, zz);
            top->AddText(m_fontTitle, 64.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y * 0.42f), IM_COL32(255, 226, 160, int(a * 255)), zz);
            if (m_sleep > 2.3f) m_sleep = 0.0f;
        }
        if (m_placeFade > 0.0f) ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(6, 8, 14, int(std::clamp(m_placeFade, 0.0f, 1.0f) * 255)));
        return usedF;
    }

    // Quests for this zone waiting at the giver: ready to hand in (ready = true), or open to take at our level.
    bool QuestsWaiting(bool ready) const {
        for (int id = 0; id < realms::QuestCount() && id < int(m_quests.size()); ++id) {
            const realms::QuestDef& q = realms::Quest(id);
            if (q.zone != m_home) continue;
            const realms::QuestState st = m_quests[std::size_t(id)].state;
            if (ready ? st == realms::QuestState::Ready : st == realms::QuestState::Open && m_progress.level >= q.minLevel) return true;
        }
        return false;
    }

    void SendQuest(int id, realms::QuestOp op) { SendWorld(realms::WorldAction::Quest, id | (int(op) << 8)); }

    // Top centre, while the zone's world boss is coming or up: its name, where, its health, the time left.
    void DrawWorldBoss(ImDrawList* dl, float k) {
        if (!m_wb.phase || m_realm != m_home) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const int left = std::max(0, int(m_wb.seconds - float(ImGui::GetTime() - m_wb.at)));
        const std::string name = realms::WorldBossName(m_home);
        const std::string where = realms::RegionName(m_zone.RegionAt(m_wb.pos), m_home);
        std::string line = m_wb.phase == 1 ? std::format("{} rises near {} in {}:{:02}", name, where, left / 60, left % 60)
                                           : std::format("{}  -  near {}  -  {}  -  leaves in {}:{:02}", name, where,
                                                         m_wb.fighting ? std::format("{} fighting it", m_wb.fighting) : std::string("nobody fighting it"), left / 60, left % 60);
        const float w = 560.0f * k, h = (m_wb.phase == 2 ? 58.0f : 36.0f) * k;
        const ImVec2 p0((screen.x - w) * 0.5f, (m_arena ? 124.0f : 14.0f) * k), p1(p0.x + w, p0.y + h); // (in battle: under the turn banner)
        dl->AddRectFilled(p0, p1, IM_COL32(30, 12, 10, 215), 10.0f * k);
        dl->AddRect(p0, p1, IM_COL32(240, 90, 60, 150), 10.0f * k, 0, 1.5f * k);
        const ImVec2 ts = m_fontSmall->CalcTextSizeA(18.0f * k, FLT_MAX, 0, line.c_str());
        dl->AddText(m_fontSmall, 18.0f * k, ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + 8 * k), IM_COL32(255, 205, 160, 255), line.c_str());
        if (m_wb.phase == 2 && m_wb.maxHp > 0) {
            const float f = std::clamp(float(m_wb.hp) / float(m_wb.maxHp), 0.0f, 1.0f);
            const ImVec2 b0(p0.x + 14 * k, p0.y + 34 * k), b1(p1.x - 14 * k, p0.y + 48 * k);
            dl->AddRectFilled(b0, b1, IM_COL32(60, 20, 16, 255), 4.0f * k);
            dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * f, b1.y), IM_COL32(220, 60, 40, 255), 4.0f * k);
            const std::string hp = std::format("{} / {}", m_wb.hp, m_wb.maxHp);
            const ImVec2 hs = m_fontSmall->CalcTextSizeA(14.0f * k, FLT_MAX, 0, hp.c_str());
            dl->AddText(m_fontSmall, 14.0f * k, ImVec2(b0.x + (b1.x - b0.x - hs.x) * 0.5f, b0.y - 1 * k), IM_COL32(255, 240, 225, 255), hp.c_str());
        }
    }

    // Under the minimap: the quests we carry, and how far along.
    void DrawQuestTracker(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        float y = m_showMap ? 50 * k + MapHeightFor(230.0f * k) + 52 * k : 60 * k;
        const float x = screen.x - 252 * k;
        bool any = false;
        for (int id = 0; id < realms::QuestCount() && id < int(m_quests.size()); ++id) {
            const auto& held = m_quests[std::size_t(id)];
            if (held.state != realms::QuestState::Active && held.state != realms::QuestState::Ready) continue;
            const realms::QuestDef& q = realms::Quest(id);
            if (!any) ShadowText(dl, m_fontSmall, 20.0f * k, ImVec2(x, y), IM_COL32(255, 205, 90, 255), "Quests   [J]"), y += 26 * k;
            any = true;
            const bool ready = held.state == realms::QuestState::Ready;
            ShadowText(dl, m_fontSmall, 19.0f * k, ImVec2(x, y), ready ? IM_COL32(140, 240, 150, 255) : IM_COL32(250, 250, 252, 255), q.name);
            y += 22 * k;
            const std::string line = ready ? std::format("Done: back to {}", realms::QuestGiver(q.zone))
                                           : std::format("{}  {}/{}", realms::QuestGoal(q), held.count, q.count);
            ShadowText(dl, m_fontSmall, 17.0f * k, ImVec2(x + 8 * k, y), IM_COL32(215, 220, 232, 245), line);
            y += 24 * k;
        }
    }

    // Talking to the quest-giver (or J: the log). What's ready to hand in, what can be taken, what we carry.
    void DrawQuests(float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        if (m_talking && glm::distance(m_me.pos, m_zone.Giver()) > realms::kGiverRange + 1.5f) m_talking = false; // (walked off)
        if (m_talking && !realms::IsSurface(m_realm)) m_talking = false;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.47f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(640 * k, std::min(640 * k, screen.y - 160 * k)));
        ImGui::PushFont(m_fontSmall);
        ImGui::Begin("##quests", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(m_fontBody);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.55f, 1.0f), "%s", m_talking ? realms::QuestGiver(m_home) : "Your quests");
        ImGui::PopFont();
        if (m_talking) ImGui::TextDisabled(m_home == realms::Realm::Darkwood ? "\"Keep your voice down. They hear well, for things without ears.\""
                                           : m_home == realms::Realm::Sunscar ? "\"Drink first. Then we talk. Out there, water is the only thing that doesn't lie.\""
                                                                             : "\"Ah, a hero! Hearthmoor could use one.\"");
        else ImGui::TextDisabled("Quests are taken from %s (Hearthmoor), %s (Ashgrove) and %s (Palmwell), and handed back to them.", realms::QuestGiver(realms::Realm::Valley),
                                 realms::QuestGiver(realms::Realm::Darkwood), realms::QuestGiver(realms::Realm::Sunscar));
        ImGui::Separator();
        ImGui::BeginChild("list", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 6 * k), false);
        int carried = 0;
        for (const auto& h : m_quests) carried += h.state == realms::QuestState::Active || h.state == realms::QuestState::Ready;
        // one section at a time: ready, carried, open (only when talking: those are the giver's)
        for (int section = 0; section < 4; ++section) {
            bool header = false;
            for (int id = 0; id < realms::QuestCount() && id < int(m_quests.size()); ++id) {
                const realms::QuestDef& q = realms::Quest(id);
                const auto& held = m_quests[std::size_t(id)];
                const bool mine = q.zone == m_home;
                const bool show = section == 0 ? held.state == realms::QuestState::Ready
                                : section == 1 ? held.state == realms::QuestState::Active
                                : section == 2 ? m_talking && mine && held.state == realms::QuestState::Open
                                               : held.state == realms::QuestState::Done;
                if (!show) continue;
                if (!header) {
                    static const char* titles[] = {"Ready to hand in", "Under way", "Work to be had", "Done"};
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.75f, 0.8f, 0.95f, 1.0f), "%s", titles[section]);
                    header = true;
                }
                ImGui::PushID(id);
                if (section == 3) {
                    ImGui::TextDisabled("  %s", q.name);
                    ImGui::PopID();
                    continue;
                }
                ImGui::BeginChild("q", ImVec2(-1, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
                const bool locked = section == 2 && m_progress.level < q.minLevel;
                ImGui::TextColored(locked ? ImVec4(0.55f, 0.58f, 0.65f, 1.0f) : ImVec4(1.0f, 0.9f, 0.65f, 1.0f), "%s", q.name);
                ImGui::SameLine();
                ImGui::TextDisabled("  level %d   %s", int(q.minLevel), realms::RealmName(q.zone));
                if (section == 2) {
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.88f, 1.0f), "\"%s\"", q.ask);
                    ImGui::PopTextWrapPos();
                }
                ImGui::Text("%s", realms::QuestGoal(q).c_str());
                if (section == 1) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.65f, 1.0f), "  %d / %d", held.count, int(q.count));
                }
                std::string reward = std::format("Reward: {} gold, {} experience", q.gold, q.xp);
                if (q.potions) reward += std::format(", {} potion{}", q.potions, q.potions > 1 ? "s" : "");
                if (const realms::ItemDef* item = realms::Item(q.item)) reward += std::string(", ") + item->name;
                ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.35f, 1.0f), "%s", reward.c_str());
                if (section == 0) {
                    ImGui::BeginDisabled(!m_talking || !mine);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.55f, 0.25f, 1.0f));
                    if (ImGui::Button("Hand it in") || (m_questTest && m_talking && mine)) SendQuest(id, realms::QuestOp::Claim);
                    ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                    if (!mine) ImGui::TextDisabled("Hand it in to %s.", realms::QuestGiver(q.zone));
                    else if (!m_talking) ImGui::TextDisabled("Hand it in to %s, on the town square.", realms::QuestGiver(q.zone));
                } else if (section == 1) {
                    if (ImGui::SmallButton("Abandon")) SendQuest(id, realms::QuestOp::Abandon);
                } else if (section == 2) {
                    const bool full = carried >= realms::kQuestsActive;
                    ImGui::BeginDisabled(locked || full);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.12f, 1.0f));
                    if (ImGui::Button("Take it on") || (m_questTest && !m_questLook && !locked && !full && (m_questWait -= ImGui::GetIO().DeltaTime) <= 0.0f)) {
                        SendQuest(id, realms::QuestOp::Accept);
                        ++carried;
                        m_questWait = 0.5f;
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                    if (locked) ImGui::SameLine(), ImGui::TextDisabled("Come back at level %d.", int(q.minLevel));
                    else if (full) ImGui::SameLine(), ImGui::TextDisabled("You carry %d quests already.", realms::kQuestsActive);
                }
                ImGui::EndChild();
                ImGui::PopID();
            }
        }
        if (carried == 0 && !m_talking) ImGui::TextDisabled("You carry no quests. %s on the town square has work.", realms::QuestGiver(m_home));
        ImGui::EndChild();
        if (ImGui::Button("Close   [Esc]", ImVec2(-1, 0)) || (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE) && !ImGui::GetIO().WantTextInput) ||
            (m_questTest && !m_questLook && m_talking && (m_questClose += ImGui::GetIO().DeltaTime) > 6.0f)) {
            m_talking = m_questLog = false;
            m_questClose = 0.0f;
            m_escUsed = true; // (Esc closed this; it doesn't also leave the realm)
            if (m_questTest) m_hunt = true; // (test: now go and do them)
        }
        ImGui::End();
        ImGui::PopFont();
    }

    // "Wood 3/4  Iron 0/2  5 gold": what a recipe costs, green where we have enough.
    void CostLine(const realms::Recipe& r) {
        bool first = true;
        for (int m = 0; m < int(realms::Mat::Count); ++m) {
            if (!r.cost[m]) continue;
            if (!first) ImGui::SameLine();
            first = false;
            const bool enough = m_gear.mats[m] >= r.cost[m];
            ImGui::TextColored(enough ? ImVec4(0.6f, 0.95f, 0.62f, 1.0f) : ImVec4(1.0f, 0.55f, 0.5f, 1.0f), "%s %d/%d  ", realms::MatName(realms::Mat(m)), int(m_gear.mats[m]), int(r.cost[m]));
        }
        if (const int price = realms::BuyPrice(r.gold, Cha()); price > 0) {
            if (!first) ImGui::SameLine();
            ImGui::TextColored(m_gear.gold >= std::uint32_t(price) ? ImVec4(1.0f, 0.84f, 0.35f, 1.0f) : ImVec4(1.0f, 0.55f, 0.5f, 1.0f), "%d gold", price);
        }
    }

    // The menu of the building we are in.
    void DrawInside(float k, bool keys) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const bool inn = m_place == realms::Place::Inn;
        const bool busy = m_sleep > 0.0f;
        if (m_place == realms::Place::Shop) return DrawShop(k, keys);
        ImGui::SetNextWindowPos(ImVec2(screen.x - 36 * k, screen.y * 0.5f), ImGuiCond_Always, ImVec2(1.0f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2((inn ? 440 : 520) * k, inn ? 0.0f : 600 * k));
        ImGui::PushFont(m_fontSmall);
        ImGui::Begin("##inside", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | (inn ? ImGuiWindowFlags_AlwaysAutoResize : 0));
        ImGui::PushFont(m_fontBody);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.55f, 1.0f), "%s", PlaceName(m_place));
        ImGui::PopFont();
        bool leave = false;
        if (inn) {
            ImGui::TextDisabled("\"A bed, a meal, and something for the road.\"");
            ImGui::Separator();
            ImGui::Text("Health %d / %d", m_hp, m_hpMax);
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.5f, 0.6f, 1.0f), "    Potions %d / %d", m_potions, realms::kPotionsMax);
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.35f, 1.0f), "    Gold %u", m_gear.gold);
            ImGui::BeginDisabled(busy);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.12f, 1.0f));
            const bool sleep = ImGui::Button(m_hp < m_hpMax ? "Sleep: heal fully (free)   [Z]" : "Sleep   [Z]", ImVec2(-1, 0)) || (keys && Input::WasKeyPressed(SDL_SCANCODE_Z));
            ImGui::PopStyleColor();
            const bool full = m_potions >= realms::kPotionsMax;
            const bool canBuy = !full && m_gear.gold >= std::uint32_t(realms::BuyPrice(realms::kPotionPrice, Cha()));
            ImGui::BeginDisabled(!canBuy);
            const bool buy = ImGui::Button(std::format("Buy a potion: {} gold   [B]", realms::BuyPrice(realms::kPotionPrice, Cha())).c_str(), ImVec2(-1, 0));
            ImGui::EndDisabled();
            int brew = -1; // the innkeeper's recipe: herbs into a potion
            for (int i = 0; i < realms::RecipeCount(); ++i)
                if (realms::GetRecipe(i).where == realms::Place::Inn) brew = i;
            bool brewed = false;
            if (brew >= 0) {
                const realms::Recipe& r = realms::GetRecipe(brew);
                const char* why = realms::CraftBlocked(m_gear, m_potions, r, Cha());
                ImGui::BeginDisabled(why != nullptr);
                brewed = ImGui::Button(std::format("Brew a potion: {} herbs (you have {})   [V]", int(r.cost[int(realms::Mat::Herb)]), int(m_gear.mats[int(realms::Mat::Herb)])).c_str(), ImVec2(-1, 0));
                ImGui::EndDisabled();
                if ((brewed || (keys && Input::WasKeyPressed(SDL_SCANCODE_V))) && !why && !busy) SendWorld(realms::WorldAction::Craft, brew);
            }
            ImGui::EndDisabled();
            if (sleep && !busy) m_sleep = 0.001f, m_slept = false;
            if ((buy || (keys && Input::WasKeyPressed(SDL_SCANCODE_B))) && canBuy && !busy) SendWorld(realms::WorldAction::BuyPotion);
            if (full) ImGui::TextDisabled("You can't carry more than %d potions.", realms::kPotionsMax);
            if (m_autopilot && !busy) { // test mode: sleep, then back out
                if (m_hp < m_hpMax) m_sleep = 0.001f, m_slept = false;
                else leave = true;
            }
        } else {
            ImGui::TextDisabled("\"Bring me wood, stone, iron and bones. I'll do the rest.\"");
            for (int m = 0; m < int(realms::Mat::Count); ++m) {
                if (m) ImGui::SameLine();
                ImGui::TextColored(m_gear.mats[m] ? ImVec4(0.75f, 0.92f, 0.7f, 1.0f) : ImVec4(0.5f, 0.54f, 0.62f, 1.0f), "%s %d  ", realms::MatName(realms::Mat(m)), int(m_gear.mats[m]));
            }
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.35f, 1.0f), "Gold %u", m_gear.gold);
            ImGui::SameLine();
            ImGui::TextDisabled("     Bag %d / %d", int(m_gear.bag.size()), realms::kBagMax);
            if (ImGui::BeginTabBar("smith")) {
                static const char* tabs[] = {"  Tools  ", "  Weapons  ", "  Armor  ", "  Charms  "};
                for (int t = 0; t < 4; ++t) {
                    if (!ImGui::BeginTabItem(tabs[t])) continue;
                    ImGui::BeginChild("recipes", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 4 * k), false);
                    for (int i = 0; i < realms::RecipeCount(); ++i) {
                        const realms::Recipe& r = realms::GetRecipe(i);
                        if (r.where != realms::Place::Smith) continue;
                        const realms::ItemDef* item = r.kind == realms::CraftKind::Item ? realms::Item(r.result) : nullptr;
                        const int tab = r.kind == realms::CraftKind::Tool ? 0 : item ? 1 + int(item->slot) : -1;
                        if (tab != t) continue;
                        const char* why = realms::CraftBlocked(m_gear, m_potions, r, Cha());
                        ImGui::PushID(i);
                        ImGui::BeginChild("recipe", ImVec2(-1, ImGui::GetTextLineHeightWithSpacing() * 3.0f + ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y - 8 * k), true, ImGuiWindowFlags_NoScrollbar);
                        if (item) {
                            ImGui::TextColored(RarityColor(*item), "%s", item->name);
                            ImGui::TextDisabled("%s", realms::ItemBonuses(*item).c_str());
                        } else {
                            const auto tool = realms::Tool(r.result);
                            ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.97f, 1.0f), "%s", realms::ToolName(tool));
                            ImGui::TextDisabled("%s", tool == realms::Tool::Pickaxe ? "Lets you mine iron (2 a vein); 2 stone a rock" : tool == realms::Tool::Axe ? "2 wood a tree instead of 1" : "2 herbs a patch instead of 1");
                        }
                        CostLine(r);
                        ImGui::BeginDisabled(why != nullptr);
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.12f, 1.0f));
                        if (ImGui::Button("Forge it")) {
                            SendWorld(realms::WorldAction::Craft, i);
                            if (m_interior) m_interior->Cheer();
                        }
                        ImGui::PopStyleColor();
                        ImGui::EndDisabled();
                        if (why) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.5f, 1.0f), "%s", why);
                        }
                        ImGui::EndChild();
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            if (m_autopilot) leave = true;
            if (m_enterTest == 2 && (m_craftWait -= ImGui::GetIO().DeltaTime) <= 0.0f) { // test: forge whatever we can
                m_craftWait = 0.8f;
                for (int i = 0; i < realms::RecipeCount(); ++i)
                    if (realms::GetRecipe(i).where == realms::Place::Smith && !realms::CraftBlocked(m_gear, m_potions, realms::GetRecipe(i), Cha())) {
                        SendWorld(realms::WorldAction::Craft, i);
                        EMBER_INFO("Craft test: {}", realms::RecipeName(realms::GetRecipe(i)));
                        break;
                    }
            }
        }
        ImGui::Spacing();
        if (ImGui::Button("Leave   [Esc]", ImVec2(-1, 0)) || (keys && Input::WasKeyPressed(SDL_SCANCODE_F))) leave = true;
        ImGui::End();
        ImGui::PopFont();
        if (leave && !busy && (m_leaveWait -= ImGui::GetIO().DeltaTime) <= 0.0f) SendWorld(realms::WorldAction::Leave), m_leaveWait = 1.0f;
    }

    // The shop: its shelves on one tab (Buy), your bag on the other (Sell). What it stocks changes every hour.
    void DrawShop(float k, bool keys) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        m_shopRestock = std::max(0.0f, m_shopRestock - ImGui::GetIO().DeltaTime);
        ImGui::SetNextWindowPos(ImVec2(screen.x - 36 * k, screen.y * 0.5f), ImGuiCond_Always, ImVec2(1.0f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(600 * k, std::min(720 * k, screen.y - 80 * k)));
        ImGui::PushFont(m_fontSmall);
        ImGui::Begin("##shop", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(m_fontBody);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.55f, 1.0f), "%s", PlaceName(m_place));
        ImGui::PopFont();
        ImGui::TextDisabled(m_home == realms::Realm::Darkwood ? "\"Bought off those who came back. Don't ask after those who didn't.\""
                            : m_home == realms::Realm::Sunscar ? "\"From every caravan that made it - and the ones that didn't. The scarab's lucky. Probably.\""
                                                              : "\"Good honest gear, priced fair. New stock every hour.\"");
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.35f, 1.0f), "Gold %u", m_gear.gold);
        ImGui::SameLine();
        ImGui::TextDisabled("     Bag %d / %d     New stock in %d min", int(m_gear.bag.size()), realms::kBagMax, int(m_shopRestock / 60.0f) + 1);
        const bool full = int(m_gear.bag.size()) >= realms::kBagMax;
        const float row = std::max(ImGui::GetTextLineHeightWithSpacing() * 3.0f, ImGui::GetTextLineHeightWithSpacing() + ImGui::GetFrameHeight()) +
                          2.0f * ImGui::GetStyle().WindowPadding.y + 4 * k;
        // what the item would change, against what's worn in its slot now (green better, red worse)
        const auto compare = [this](const realms::ItemDef& item) {
            const realms::ItemDef* worn = realms::Item(m_gear.equipped[int(item.slot == realms::ItemSlot::RingLeft ? realms::ItemSlot::RingRight : item.slot)]);
            const int now[6] = {item.physAttack, item.magicAttack, item.physDefense, item.magicDefense, item.hp, item.speed};
            const int was[6] = {worn ? worn->physAttack : 0, worn ? worn->magicAttack : 0, worn ? worn->physDefense : 0,
                                worn ? worn->magicDefense : 0, worn ? worn->hp : 0, worn ? worn->speed : 0};
            static const char* names[6] = {"Atk", "Mag", "Def", "MDef", "HP", "Spd"};
            bool any = false;
            for (int i = 0; i < 6; ++i) {
                const int d = now[i] - was[i];
                if (!d) continue;
                if (any) ImGui::SameLine(0, 10);
                any = true;
                ImGui::TextColored(d > 0 ? ImVec4(0.55f, 0.95f, 0.6f, 1.0f) : ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%+d %s", d, names[i]);
            }
            if (!any) ImGui::TextDisabled("same as what you wear");
            else {
                ImGui::SameLine(0, 10);
                ImGui::TextDisabled("vs %s", worn ? worn->name : "nothing");
            }
        };
        if (ImGui::BeginTabBar("shop")) {
            if (ImGui::BeginTabItem("  Buy  ")) {
                ImGui::BeginChild("stock", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 6 * k), false);
                if (m_shopStock.empty()) ImGui::TextDisabled("The shelves are bare. Come back in a little while.");
                for (std::size_t i = 0; i < m_shopStock.size(); ++i) {
                    const std::uint8_t id = m_shopStock[i];
                    const realms::ItemDef* item = realms::Item(id);
                    if (!item) continue;
                    const int price = realms::BuyPrice(realms::ShopPrice(id), Cha());
                    ImGui::PushID(int(i));
                    ImGui::BeginChild("ware", ImVec2(-1, row), true, ImGuiWindowFlags_NoScrollbar);
                    if (ImGui::BeginTable("w", 3)) {
                    ImGui::TableSetupColumn("icon", ImGuiTableColumnFlags_WidthFixed, row - 2.0f * ImGui::GetStyle().WindowPadding.y);
                    ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("buy", ImGuiTableColumnFlags_WidthFixed, 116 * k);
                    ImGui::TableNextColumn();
                    ItemIcon(id, row - 2.0f * ImGui::GetStyle().WindowPadding.y - 4 * k);
                    ImGui::TableNextColumn();
                    ImGui::TextColored(RarityColor(*item), "%s", item->name);
                    ImGui::SameLine();
                    ImGui::TextDisabled(" %s", realms::SlotName(item->slot));
                    ImGui::TextDisabled("%s", realms::ItemBonuses(*item).c_str());
                    compare(*item);
                    ImGui::TableNextColumn();
                    const bool afford = m_gear.gold >= std::uint32_t(price);
                    ImGui::TextColored(afford ? ImVec4(1.0f, 0.84f, 0.35f, 1.0f) : ImVec4(1.0f, 0.55f, 0.5f, 1.0f), "%d gold", price);
                    ImGui::BeginDisabled(!afford || full);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.12f, 1.0f));
                    if (ImGui::Button("Buy", ImVec2(110 * k, 0))) {
                        SendWorld(realms::WorldAction::Buy, id);
                        if (m_interior) m_interior->Cheer();
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                    ImGui::EndTable();
                    }
                    ImGui::EndChild();
                    ImGui::PopID();
                }
                if (full) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.5f, 1.0f), "Your bag is full: sell something first.");
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("  Sell  ")) {
                ImGui::BeginChild("bag", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2 - 10 * k), false);
                if (m_gear.bag.empty()) ImGui::TextDisabled("Your bag is empty. (What you wear isn't for sale: take it off first.)");
                for (std::size_t i = 0; i < m_gear.bag.size(); ++i) {
                    const realms::ItemDef* item = realms::Item(m_gear.bag[i]);
                    if (!item) continue;
                    ImGui::PushID(int(i));
                    ImGui::BeginChild("own", ImVec2(-1, row), true, ImGuiWindowFlags_NoScrollbar);
                    if (ImGui::BeginTable("o", 3)) {
                    ImGui::TableSetupColumn("icon", ImGuiTableColumnFlags_WidthFixed, row - 2.0f * ImGui::GetStyle().WindowPadding.y);
                    ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("sell", ImGuiTableColumnFlags_WidthFixed, 116 * k);
                    ImGui::TableNextColumn();
                    ItemIcon(m_gear.bag[i], row - 2.0f * ImGui::GetStyle().WindowPadding.y - 4 * k);
                    ImGui::TableNextColumn();
                    ImGui::TextColored(RarityColor(*item), "%s", item->name);
                    ImGui::TextDisabled("%s", realms::ItemBonuses(*item).c_str());
                    compare(*item);
                    ImGui::TableNextColumn();
                    ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeightWithSpacing()));
                    if (ImGui::Button(std::format("Sell {} g", realms::SellPrice(item->value, Cha())).c_str(), ImVec2(110 * k, 0))) SendItem(realms::ItemAction::Sell, i);
                    ImGui::EndTable();
                    }
                    ImGui::EndChild();
                    ImGui::PopID();
                }
                ImGui::EndChild();
                int junk = 0, junkGold = 0; // commons in the bag
                for (std::uint8_t id : m_gear.bag)
                    if (const realms::ItemDef* item = realms::Item(id); item && item->rarity == realms::Rarity::Common) ++junk, junkGold += realms::SellPrice(item->value, Cha());
                ImGui::BeginDisabled(junk == 0 || m_sellJunk > 0);
                if (ImGui::Button(std::format("Sell every common item in the bag ({} for {} gold)", junk, junkGold).c_str(), ImVec2(-1, 0))) m_sellJunk = junk;
                ImGui::EndDisabled();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        if (m_sellJunk > 0 && (m_craftWait -= ImGui::GetIO().DeltaTime) <= 0.0f) { // one at a time (each waits for the bag to come back)
            m_craftWait = 0.15f;
            --m_sellJunk;
            for (std::size_t i = m_gear.bag.size(); i-- > 0;)
                if (const realms::ItemDef* item = realms::Item(m_gear.bag[i]); item && item->rarity == realms::Rarity::Common) {
                    SendItem(realms::ItemAction::Sell, i);
                    break;
                }
        }
        bool leave = ImGui::Button("Leave   [Esc]", ImVec2(-1, 0)) || (keys && Input::WasKeyPressed(SDL_SCANCODE_F));
        if (m_enterTest == int(realms::Place::Shop) && (m_craftWait -= ImGui::GetIO().DeltaTime) <= 0.0f && m_shopBuys < 2) { // test: buy the cheapest thing, twice
            m_craftWait = 2.0f;
            int cheapest = -1, best = 1 << 30;
            for (std::uint8_t id : m_shopStock)
                if (const int price = realms::BuyPrice(realms::ShopPrice(id), Cha()); price < best && m_gear.gold >= std::uint32_t(price)) best = price, cheapest = id;
            if (cheapest > 0) SendWorld(realms::WorldAction::Buy, cheapest), ++m_shopBuys, EMBER_INFO("Shop test: bought item {}", cheapest);
        }
        (void)leave;
        ImGui::End();
        ImGui::PopFont();
        if (leave && (m_leaveWait -= ImGui::GetIO().DeltaTime) <= 0.0f) SendWorld(realms::WorldAction::Leave), m_leaveWait = 1.0f;
    }

    void DrawNameTags(ImDrawList* dl, float k) {
        glm::mat4 view, proj;
        glm::vec3 eye;
        if (!m_world.CameraMatrices(GetWindow().AspectRatio(), view, proj, eye)) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        for (auto& [id, a] : m_avatars) {
            if (!a.seen || !a.root.Valid()) continue;
            const glm::vec4 clip = proj * view * glm::vec4(a.root.Local().position + glm::vec3(0, 2.25f, 0), 1.0f);
            if (clip.w <= 0.0f) continue;
            const glm::vec2 ndc = glm::vec2(clip) / clip.w;
            if (std::abs(ndc.x) > 1.1f || std::abs(ndc.y) > 1.1f) continue;
            const float size = 19.0f * k;
            const std::string tag = std::format("{}  Lv {}", a.name, a.level);
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, tag.c_str());
            const ImVec2 p((ndc.x * 0.5f + 0.5f) * screen.x - ts.x * 0.5f, (0.5f - ndc.y * 0.5f) * screen.y - ts.y);
            const bool me = id == m_myId;
            dl->AddRectFilled(ImVec2(p.x - 6, p.y - 2), ImVec2(p.x + ts.x + 6, p.y + ts.y + 2), IM_COL32(0, 0, 0, 110), 6.0f);
            const bool mate = std::any_of(m_party.begin(), m_party.end(), [id](const PartyMember& m) { return m.id == id; });
            dl->AddText(m_fontSmall, size, p, me ? IM_COL32(255, 215, 100, 255) : mate ? IM_COL32(140, 240, 165, 255) : IM_COL32(240, 240, 245, 235), tag.c_str());
        }
        for (auto& [id, mv] : m_monsters) { // skeletons close by: a red tag
            if (!mv.visible || mv.dying >= 0.0f || !mv.root.Valid()) continue;
            const glm::vec3 wp = mv.root.Local().position;
            if (glm::distance(glm::vec2(wp.x, wp.z), m_me.pos) > 16.0f) continue;
            const glm::vec4 clip = proj * view * glm::vec4(wp + glm::vec3(0, mv.boss ? 3.6f : mv.elite ? 2.8f : 2.15f, 0), 1.0f);
            if (clip.w <= 0.0f) continue;
            const glm::vec2 ndc = glm::vec2(clip) / clip.w;
            const std::string named = mv.boss ? std::string(realms::BossName(m_realm)) : std::format("{}{}", mv.elite ? "Elite " : "", realms::MonsterName(mv.kind));
            const char* label = named.c_str();
            const float size = (mv.elite ? 20.0f : 17.0f) * k;
            const ImVec2 ts = m_fontSmall->CalcTextSizeA(size, FLT_MAX, 0, label);
            const ImVec2 p((ndc.x * 0.5f + 0.5f) * screen.x - ts.x * 0.5f, (0.5f - ndc.y * 0.5f) * screen.y - ts.y);
            dl->AddRectFilled(ImVec2(p.x - 5, p.y - 2), ImVec2(p.x + ts.x + 5, p.y + ts.y + 2), IM_COL32(60, 0, 0, 120), 6.0f);
            dl->AddText(m_fontSmall, size, p, mv.boss ? IM_COL32(255, 90, 110, 255) : mv.elite ? IM_COL32(255, 200, 70, 255) : IM_COL32(255, 120, 100, 240), label);
        }
    }

    void AddChat(const std::string& who, const std::string& text, realms::ChatChannel channel = realms::ChatChannel::System) {
        if (!who.empty() && channel == realms::ChatChannel::System) channel = realms::ChatChannel::Say;
        m_chat.push_back({who, text, m_clock, channel});
        while (m_chat.size() > 80) m_chat.pop_front();
    }

    static std::string ChatText(const ChatLine& c) {
        using realms::ChatChannel;
        switch (c.channel) {
            case ChatChannel::Say: return c.who + ": " + c.text;
            case ChatChannel::Party: return "[Party] " + c.who + ": " + c.text;
            case ChatChannel::Whisper: return "[From " + c.who + "] " + c.text;
            case ChatChannel::WhisperSent: return "[To " + c.who + "] " + c.text;
            default: return c.text;
        }
    }
    static ImU32 ChatColor(realms::ChatChannel channel, int alpha) {
        using realms::ChatChannel;
        switch (channel) {
            case ChatChannel::Say: return IM_COL32(245, 245, 245, alpha);
            case ChatChannel::Party: return IM_COL32(120, 225, 150, alpha);
            case ChatChannel::Whisper: return IM_COL32(240, 150, 240, alpha);
            case ChatChannel::WhisperSent: return IM_COL32(205, 140, 215, alpha);
            default: return IM_COL32(255, 220, 140, alpha);
        }
    }

    // Chat: what was typed goes to everyone ("say"), unless it starts with a command (see /help).
    void SendChat(realms::ChatChannel channel, const std::string& to, const std::string& text) {
        const std::string clean = realms::CleanChat(text);
        if (clean.empty()) return;
        realms::Writer w(Msg::Chat);
        w.U8(std::uint8_t(channel));
        w.Str(to, realms::kNameMax);
        w.Str(clean, realms::kChatMax);
        Send(w, true);
    }
    void SendParty(realms::PartyAction action, const std::string& name = {}) {
        realms::Writer w(Msg::PartyAct);
        w.U8(std::uint8_t(action));
        w.Str(name, realms::kNameMax);
        Send(w, true);
    }
    void RunChat(const std::string& line) {
        using realms::ChatChannel;
        using realms::PartyAction;
        if (line.empty()) return;
        if (line[0] != '/') return SendChat(ChatChannel::Say, {}, line);
        std::string cmd = line.substr(1), rest;
        if (const auto sp = cmd.find(' '); sp != std::string::npos) rest = cmd.substr(sp + 1), cmd = cmd.substr(0, sp);
        for (char& c : cmd) c = char(std::tolower(static_cast<unsigned char>(c)));
        const auto firstWord = [&](std::string& word, std::string& after) {
            const auto sp = rest.find(' ');
            word = rest.substr(0, sp);
            after = sp == std::string::npos ? std::string() : rest.substr(sp + 1);
        };
        std::string who, text;
        if (cmd == "p" || cmd == "party") return SendChat(ChatChannel::Party, {}, rest);
        if (cmd == "s" || cmd == "say") return SendChat(ChatChannel::Say, {}, rest);
        if (cmd == "w" || cmd == "whisper" || cmd == "t" || cmd == "tell") {
            firstWord(who, text);
            if (who.empty() || text.empty()) return AddChat("", "Whisper: /w <name> <message>");
            return SendChat(ChatChannel::Whisper, who, text);
        }
        if (cmd == "r" || cmd == "reply") {
            if (m_lastWhisper.empty()) return AddChat("", "No one has whispered to you yet.");
            return SendChat(ChatChannel::Whisper, m_lastWhisper, rest);
        }
        if (cmd == "invite" || cmd == "inv") return rest.empty() ? AddChat("", "Invite: /invite <name>") : SendParty(PartyAction::Invite, rest);
        if (cmd == "leave") return SendParty(PartyAction::Leave);
        if (cmd == "kick") return rest.empty() ? AddChat("", "Remove from your party: /kick <name>") : SendParty(PartyAction::Kick, rest);
        if (cmd == "lead") return rest.empty() ? AddChat("", "Hand over the lead: /lead <name>") : SendParty(PartyAction::Lead, rest);
        if (cmd == "who") {
            std::vector<std::string> names;
            for (const auto& [id, a] : m_avatars) names.push_back(std::format("{} ({} {})", a.name, a.level, realms::ClassName(a.cls)));
            std::sort(names.begin(), names.end());
            std::string list;
            for (const std::string& n : names) list += (list.empty() ? "" : ", ") + n;
            return AddChat("", std::format("{} in the realm: {}", names.size(), list));
        }
        if (cmd == "help" || cmd == "?") {
            AddChat("", "Chat: just type to talk to everyone.  /p <text> your party  /w <name> <text> whisper  /r <text> answer the last whisper");
            AddChat("", "Party: /invite <name>  /leave  /kick <name>  /lead <name>  (or the Social tab, O)   /who: who's in the realm");
            return;
        }
        AddChat("", std::format("Unknown command /{}. Type /help for the list.", cmd));
    }

    void DrawChat(float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        float y = screen.y - 70 * k;
        int shown = 0;
        const int most = m_chatOpen ? 14 : 8;
        if (m_chatOpen) { // a dark panel behind the history while typing
            const float h = float(std::min<int>(most, int(m_chat.size()))) * 26 * k + 8 * k;
            dl->AddRectFilled(ImVec2(10 * k, y - h), ImVec2(16 * k + 760 * k, y + 2 * k), IM_COL32(8, 10, 18, 150), 8.0f * k);
        }
        for (auto it = m_chat.rbegin(); it != m_chat.rend() && shown < most; ++it, ++shown) {
            const float age = m_clock - it->time;
            if (!m_chatOpen && age > 14.0f) break;
            const int alpha = m_chatOpen ? 255 : int(255 * std::clamp(14.0f - age, 0.0f, 1.0f));
            y -= 26 * k;
            ShadowText(dl, m_fontSmall, 20.0f * k, ImVec2(20 * k, y), ChatColor(it->channel, alpha), ChatText(*it));
        }
        if (!m_chatOpen && (Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasKeyPressed(SDL_SCANCODE_SLASH)) && !ImGui::GetIO().WantTextInput) {
            m_chatOpen = true;
            m_focusChat = true;
            if (Input::WasKeyPressed(SDL_SCANCODE_SLASH) && m_chatLine.empty()) m_chatLine = "/";
            return;
        }
        if (!m_chatOpen) return;
        ImGui::SetNextWindowPos(ImVec2(16 * k, screen.y - 60 * k));
        ImGui::SetNextWindowSize(ImVec2(620 * k, 0));
        ImGui::Begin("##chat", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        ImGui::PushFont(m_fontSmall);
        if (m_focusChat) {
            ImGui::SetKeyboardFocusHere();
            m_focusChat = false;
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##say", "Talk to everyone   /p party   /w name whisper   /help", &m_chatLine,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            RunChat(m_chatLine);
            m_chatLine.clear();
            m_chatOpen = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_chatLine.clear();
            m_chatOpen = false;
        }
        ImGui::PopFont();
        ImGui::End();
    }

    // Your party (under your hero plate) and an open invitation (top centre).
    void DrawParty(ImDrawList* dl, float k) {
        static const ImU32 classColor[] = {IM_COL32(90, 140, 230, 255), IM_COL32(220, 90, 70, 255), IM_COL32(170, 110, 240, 255), IM_COL32(90, 200, 130, 255),
                                           IM_COL32(230, 180, 70, 255)};
        float y = 168 * k;
        for (const PartyMember& m : m_party) {
            if (m.id == m_myId) continue;
            const ImVec2 p0(20 * k, y), p1(p0.x + 250 * k, p0.y + 46 * k);
            dl->AddRectFilled(p0, p1, IM_COL32(14, 17, 26, 210), 10.0f * k);
            dl->AddRect(p0, p1, IM_COL32(120, 225, 150, 90), 10.0f * k, 0, 1.2f * k);
            dl->AddCircleFilled(ImVec2(p0.x + 20 * k, p0.y + 23 * k), 13 * k, classColor[m.cls]);
            const std::string lv = std::to_string(m.level);
            const ImVec2 ls = m_fontSmall->CalcTextSizeA(15.0f * k, FLT_MAX, 0, lv.c_str());
            dl->AddText(m_fontSmall, 15.0f * k, ImVec2(p0.x + 20 * k - ls.x * 0.5f, p0.y + 23 * k - ls.y * 0.5f), IM_COL32(255, 255, 255, 255), lv.c_str());
            const std::string label = std::format("{}{}{}", m.id == m_partyLeader ? "* " : "", m.name,
                                                  m.realm != int(m_realm) ? "  (elsewhere)" : m.battle ? "  (fighting)" : "");
            dl->AddText(m_fontSmall, 16.0f * k, ImVec2(p0.x + 42 * k, p0.y + 4 * k), IM_COL32(235, 240, 245, 255), label.c_str());
            const float health = std::clamp(float(m.hp) / float(m.maxHp), 0.0f, 1.0f);
            const ImVec2 h0(p0.x + 42 * k, p0.y + 26 * k), h1(p1.x - 10 * k, p0.y + 37 * k);
            dl->AddRectFilled(h0, h1, IM_COL32(40, 44, 66, 255), 4.0f * k);
            if (health > 0.0f)
                dl->AddRectFilled(h0, ImVec2(h0.x + (h1.x - h0.x) * health, h1.y),
                                  health < 0.35f ? IM_COL32(225, 70, 60, 255) : health < 0.7f ? IM_COL32(225, 180, 60, 255) : IM_COL32(80, 200, 105, 255), 4.0f * k);
            y += 52 * k;
        }
        if (m_invite.from && m_clock - m_invite.time > realms::kInviteSeconds) m_invite = {};
        if (!m_invite.from) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, 90 * k), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::Begin("##invite", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(m_fontSmall);
        ImGui::Text("%s invites you to their party.", m_invite.name.c_str());
        const bool typing = ImGui::GetIO().WantTextInput;
        const bool yes = ImGui::Button("Join  (Y)", ImVec2(150 * k, 0)) || (!typing && Input::WasKeyPressed(SDL_SCANCODE_Y));
        ImGui::SameLine();
        const bool no = ImGui::Button("No thanks  (N)", ImVec2(150 * k, 0)) || (!typing && Input::WasKeyPressed(SDL_SCANCODE_N));
        ImGui::PopFont();
        ImGui::End();
        if (yes) SendParty(realms::PartyAction::Accept), m_invite = {};
        else if (no) SendParty(realms::PartyAction::Decline), m_invite = {};
    }

    // The Social tab: who's in the realm, and your party.
    void SocialTab(float k) {
        const bool leader = m_party.empty() || m_partyLeader == m_myId;
        ImGui::SeparatorText(m_party.empty() ? "Your party: none yet" : std::format("Your party ({} of {})", m_party.size(), realms::kPartyMax).c_str());
        if (m_party.empty())
            ImGui::TextDisabled("Invite heroes below. A party sees each other on the map, talks with /p, and gets +%d%% experience from battles won together.",
                                realms::kPartyBonusPercent);
        for (const PartyMember& m : m_party) {
            ImGui::PushID(int(m.id));
            ImGui::Text("%s%s   level %d %s   %d / %d HP%s", m.id == m_partyLeader ? "* " : "  ", m.name.c_str(), m.level, realms::ClassName(CharacterClass(m.cls)),
                        m.hp, m.maxHp, m.battle ? "   (fighting)" : "");
            if (m.id != m_myId && m_partyLeader == m_myId) {
                ImGui::SameLine(560 * k);
                if (ImGui::SmallButton("Make leader")) SendParty(realms::PartyAction::Lead, m.name);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) SendParty(realms::PartyAction::Kick, m.name);
            }
            ImGui::PopID();
        }
        if (!m_party.empty() && ImGui::Button("Leave the party")) SendParty(realms::PartyAction::Leave);
        ImGui::Spacing();
        std::vector<const Avatar*> others;
        for (const auto& [id, a] : m_avatars)
            if (id != m_myId) others.push_back(&a);
        std::sort(others.begin(), others.end(), [](const Avatar* a, const Avatar* b) { return a->name < b->name; });
        ImGui::SeparatorText(std::format("In the realm ({})", others.size() + 1).c_str());
        ImGui::InputTextWithHint("##find", "Find a hero", &m_socialFilter);
        ImGui::BeginChild("players", ImVec2(0, 0), ImGuiChildFlags_Borders);
        std::string filter = m_socialFilter;
        for (char& c : filter) c = char(std::tolower(static_cast<unsigned char>(c)));
        for (const Avatar* a : others) {
            std::string lower = a->name;
            for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (!filter.empty() && lower.find(filter) == std::string::npos) continue;
            const bool mate = std::any_of(m_party.begin(), m_party.end(), [&](const PartyMember& m) { return m.name == a->name; });
            ImGui::PushID(a->name.c_str());
            ImGui::TextColored(mate ? ImVec4(0.5f, 0.9f, 0.6f, 1.0f) : ImVec4(0.92f, 0.92f, 0.95f, 1.0f), "%s", a->name.c_str());
            ImGui::SameLine(220 * k);
            ImGui::TextDisabled("level %d %s", a->level, realms::ClassName(a->cls));
            ImGui::SameLine(520 * k);
            if (ImGui::SmallButton("Whisper")) {
                m_chatLine = std::format("/w {} ", a->name);
                m_chatOpen = m_focusChat = true;
                m_showSheet = false;
            }
            if (!mate && leader && int(m_party.size()) < realms::kPartyMax) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Invite")) SendParty(realms::PartyAction::Invite, a->name);
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    // ======================================================================================
    // Title: log in (or make an account), then choose, make, restyle or let go of your heroes. The
    // server keeps everything about them (their look too); this computer only remembers the account name.
    // ======================================================================================

    void DraftClassSpread() { // the class's suggested ability scores
        std::uint8_t spread[6];
        realms::ClassAbilities(CharacterClass(m_draft.cls), spread);
        std::copy(std::begin(spread), std::end(spread), m_draft.abilities.begin());
    }

    void StartCreating() {
        m_creating = true;
        m_draft = Hero{};
        m_draft.name = m_heroes.empty() && m_autoPlay ? m_name : std::string();
        DraftClassSpread();
        m_previewYaw = 0.0f;
        m_editing = -1;
        m_status.clear();
    }
    void StartEditing(int index) { // a new look for one of your heroes (name, class and abilities stay)
        StartCreating();
        m_draft = m_heroes[std::size_t(index)];
        m_editing = index;
        m_createTab = 0;
    }

    // The hero standing on the town square behind the title and creation panels.
    void UpdatePreview(float dt) {
        const bool show = (m_state == State::Account || m_testCreate) && m_view.empty() && (m_cmdConnect.empty() || m_stopAtHeroes) && (m_creating || m_hero >= 0);
        if (!show) {
            if (m_preview.Valid()) m_world.DestroyEntity(m_preview), m_preview = {}, m_previewKey = -1;
            return;
        }
        const Hero& h = m_creating ? m_draft : m_heroes[std::size_t(m_hero)];
        const std::uint64_t gear = std::uint64_t(h.worn.head) | std::uint64_t(h.worn.main) << 8 | std::uint64_t(h.worn.off) << 16 | std::uint64_t(h.worn.feet) << 24;
        const std::int64_t key = std::int64_t(((h.look * 31u + std::uint64_t(h.cls)) * 1000003u + gear * 7u + std::uint64_t(m_creating) * 13u) & 0x7FFFFFFFFFFFFFFFull); // (every class, look and outfit its own)
        if (key != m_previewKey) { // a different class or outfit: dress a new one
            if (m_preview.Valid()) m_world.DestroyEntity(m_preview);
            m_preview = m_world.CreateEntity("Preview");
            const glm::vec2 at = m_zone.Resolve(m_zone.TownSquare() + glm::vec2(1.5f, 7.5f), 1.0f);
            m_preview.Local().position = {at.x, 0.0f, at.y};
            const realms::MaskArt art = realms::MaskArt::FromHex(h.mask);
            const realms::client::Worn worn = m_creating && m_editing < 0
                                                  ? realms::client::Worn{0, realms::StartMainHand(CharacterClass(h.cls)), realms::StartOffHand(CharacterClass(h.cls)), realms::kStartFeet}
                                                  : h.worn; // (a new hero: what they'll start in)
            Entity model = realms::client::SpawnHero(m_world, CharacterClass(h.cls), m_preview, h.look, &art, worn);
            m_previewMask = h.mask;
            if (m_previewKey >= 0 && m_previewClass != h.cls) realms::client::PlayOnce(model, "Cheer"), m_previewCheer = 1.6f;
            m_previewModel = model;
            m_previewKey = key;
            m_previewClass = h.cls;
        }
        if (h.mask != m_previewMask && m_previewModel.Valid()) { // (repainted: just the mask's texture)
            realms::client::ApplyMask(m_previewModel, realms::MaskArt::FromHex(h.mask), (h.look & realms::look::kMask) != 0);
            m_previewMask = h.mask;
        }
        if (m_previewCheer > 0.0f && (m_previewCheer -= dt) <= 0.0f) realms::client::BackToLocomotion(m_previewModel);
        if (!ImGui::GetIO().WantCaptureMouse && Input::IsMouseDown(MouseButton::Left)) m_previewYaw += Input::MouseDelta().x * 0.012f; // drag to turn
        m_preview.Local().rotation = realms::client::Yaw(glm::pi<float>() + 0.35f + m_previewYaw);
    }

    void DrawLogin(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(screen.x, screen.y * 0.3f), IM_COL32(8, 12, 24, 200), IM_COL32(8, 12, 24, 200), IM_COL32(0, 0, 0, 0),
                                    IM_COL32(0, 0, 0, 0));
        if (m_testCreate && m_state != State::Account) return DrawCreate(dl, k); // (tests: the creator, offline)
        if (m_travelling && m_state == State::Connecting) { // on the road between zones
            m_travelClock += ImGui::GetIO().DeltaTime;
            dl->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(6, 10, 8, 255));
            const std::string say = std::format("The road to {}{}", realms::RealmName(m_travelTo), std::string(std::size_t(int(m_travelClock * 2.0f) % 4), '.'));
            const ImVec2 ts = m_fontTitle->CalcTextSizeA(52.0f * k, FLT_MAX, 0, say.c_str());
            ShadowText(dl, m_fontTitle, 52.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y * 0.44f), IM_COL32(200, 230, 190, 255), say);
            return;
        }
        if (m_state == State::Account) {
            if (m_heroes.empty() && !m_creating && !m_waiting && !m_autoPlay && !m_heroListShown) StartCreating(); // (a new account: straight to making a hero)
            if (m_creating) return DrawCreate(dl, k);
        }
        const char* title = "EMBER REALMS";
        const ImVec2 ts = m_fontTitle->CalcTextSizeA(84.0f * k, FLT_MAX, 0, title);
        ShadowText(dl, m_fontTitle, 84.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y * 0.04f), IM_COL32(255, 210, 110, 255), title);
        if (m_state == State::Account) DrawHeroList(dl, k);
        else DrawAccountForm(k);
        { // the settings, before playing too (a small button in the corner)
            const ImVec2 screen = ImGui::GetIO().DisplaySize;
            ImGui::SetNextWindowPos(ImVec2(screen.x - 20 * k, screen.y - 20 * k), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
            ImGui::Begin("##settingsButton", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            ImGui::PushFont(m_fontSmall);
            if (ImGui::Button("Settings")) m_loginSettings = !m_loginSettings;
            ImGui::PopFont();
            ImGui::End();
            if (m_loginSettings) {
                ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
                ImGui::SetNextWindowSize(ImVec2(700 * k, 600 * k), ImGuiCond_Always);
                ImGui::PushFont(m_fontSmall);
                if (ImGui::Begin("Settings", &m_loginSettings, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize)) SettingsTab(k);
                ImGui::End();
                ImGui::PopFont();
            }
        }
    }

    // Logged out: the account, its password, the server.
    void DrawAccountForm(float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const bool busy = m_state == State::Connecting;
        const bool make = m_loginMode == 1;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.58f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(440 * k, 0));
        ImGui::Begin("##account", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(m_fontSmall);
        if (ImGui::BeginTabBar("mode")) {
            if (ImGui::BeginTabItem("  Log in  ", nullptr, m_loginModeSet && !make ? ImGuiTabItemFlags_SetSelected : 0)) m_loginMode = 0, ImGui::EndTabItem();
            if (ImGui::BeginTabItem("  Create account  ", nullptr, m_loginModeSet && make ? ImGuiTabItemFlags_SetSelected : 0)) m_loginMode = 1, ImGui::EndTabItem();
            m_loginModeSet = false;
            ImGui::EndTabBar();
        }
        ImGui::BeginDisabled(busy);
        ImGui::Spacing();
        ImGui::TextDisabled("Account name");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing() && m_account.empty()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##acct", "3 to 16 letters or numbers", &m_account, ImGuiInputTextFlags_CharsNoBlank);
        ImGui::TextDisabled("Password");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing() && !m_account.empty()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##pw", make ? "at least 6 characters" : "", &m_password, ImGuiInputTextFlags_Password);
        if (make) {
            ImGui::TextDisabled("Password again");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##pw2", &m_password2, ImGuiInputTextFlags_Password);
        }
        ImGui::Checkbox("Remember my account name", &m_rememberAccount);
        ImGui::SeparatorText("Server");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##addr", &m_address);
        ImGui::Spacing();
        const std::string clean = realms::CleanAccount(m_account);
        std::string problem;
        if (clean.empty()) problem = "Your account name needs 3 to 16 letters or numbers (and _ - . if you like), no spaces.";
        else if (make && m_password.size() < 6) problem = "Choose a password of at least 6 characters.";
        else if (make && m_password != m_password2) problem = "The two passwords don't match.";
        else if (!make && m_password.empty()) problem = "Type your password.";
        ImGui::PushFont(m_fontBody);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.58f, 0.18f, 1.0f));
        ImGui::BeginDisabled(!problem.empty());
        const bool go = ImGui::Button(make ? "Create account" : "Log in", ImVec2(-1, 0)) || (!busy && problem.empty() && ImGui::IsKeyPressed(ImGuiKey_Enter));
        ImGui::EndDisabled();
        ImGui::PopStyleColor(2);
        ImGui::PopFont();
        ImGui::EndDisabled();
        if (go && !busy && problem.empty()) {
            m_password2.clear();
            Connect(make);
        }
        const std::string& say = !m_status.empty() ? m_status : problem;
        if (!say.empty() && !(busy && say == problem)) {
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(m_state == State::Disconnected ? ImVec4(1.0f, 0.6f, 0.5f, 1.0f) : m_status.empty() ? ImVec4(0.7f, 0.72f, 0.8f, 1.0f) : ImVec4(0.8f, 0.9f, 1.0f, 1.0f), "%s",
                               say.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!m_untrustedKey.empty() && m_state == State::Disconnected) { // the server's key changed: the player decides
            ImGui::Spacing();
            if (ImGui::Button(std::format("Trust it: {} is the real server", m_untrustedAddr).c_str(), ImVec2(-1, 0)) && problem.empty()) {
                m_trustAddr = m_untrustedAddr, m_trustKey = m_untrustedKey;
                m_untrustedAddr.clear(), m_untrustedKey.clear();
                Connect(make);
            }
        }
        if (make) {
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Your password never leaves this computer: the server keeps only a key made from it. Heroes from before accounts: "
                                "make an account with your hero's name to claim them.");
            ImGui::PopTextWrapPos();
        }
        ImGui::PopFont();
        ImGui::End();
    }

    // Logged in: the account's heroes.
    void DrawHeroList(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const bool busy = m_waiting;
        ImGui::SetNextWindowPos(ImVec2(screen.x - 40 * k, screen.y * 0.56f), ImGuiCond_Always, ImVec2(1.0f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(430 * k, 0));
        ImGui::Begin("##title", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(m_fontSmall);
        ImGui::BeginDisabled(busy);
        ImGui::SeparatorText(std::format("{}'s heroes", m_accountName).c_str());
        if (m_heroes.empty()) ImGui::TextDisabled("No heroes yet.");
        for (int i = 0; i < int(m_heroes.size()); ++i) {
            const Hero& h = m_heroes[std::size_t(i)];
            ImGui::PushID(i);
            const bool on = i == m_hero;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
            if (ImGui::Button(std::format("{}   -   level {} {}", h.name, h.level, realms::ClassName(CharacterClass(h.cls))).c_str(), ImVec2(-1, 0)))
                m_hero = i, m_previewYaw = 0.0f;
            if (on) ImGui::PopStyleColor();
            if (on && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) PlayHero();
            ImGui::PopID();
        }
        const float third = (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
        ImGui::BeginDisabled(int(m_heroes.size()) >= realms::kHeroesPerAccount);
        if (ImGui::Button("+  New hero", ImVec2(third, 0))) StartCreating();
        ImGui::EndDisabled();
        if (int(m_heroes.size()) >= realms::kHeroesPerAccount && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("An account holds up to %d heroes.", realms::kHeroesPerAccount);
        ImGui::SameLine();
        ImGui::BeginDisabled(m_hero < 0);
        if (ImGui::Button("Change look", ImVec2(third, 0))) StartEditing(m_hero);
        ImGui::SameLine();
        if (ImGui::Button("Let go...", ImVec2(third, 0))) ImGui::OpenPopup("letgo"), m_confirm.clear();
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("letgo")) {
            const Hero& h = m_heroes[std::size_t(std::max(0, m_hero))];
            ImGui::Text("Let %s the level %d %s go for good?", h.name.c_str(), h.level, realms::ClassName(CharacterClass(h.cls)));
            ImGui::TextDisabled("Everything they have goes with them. Type their name to be sure:");
            ImGui::SetNextItemWidth(220 * k);
            ImGui::InputText("##confirm", &m_confirm);
            ImGui::BeginDisabled(m_confirm != h.name);
            if (ImGui::Button("Let them go")) {
                realms::Writer w(Msg::HeroDelete);
                w.U8(std::uint8_t(m_hero));
                Send(w, true);
                m_waiting = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Keep them")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::Spacing();
        ImGui::PushFont(m_fontBody);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.58f, 0.18f, 1.0f));
        ImGui::BeginDisabled(m_hero < 0);
        const bool go = ImGui::Button("Enter the realm", ImVec2(-1, 0)) || (m_hero >= 0 && !busy && ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsPopupOpen("letgo"));
        ImGui::EndDisabled();
        ImGui::PopStyleColor(2);
        ImGui::PopFont();
        ImGui::EndDisabled();
        if (go && !busy) PlayHero();
        if (ImGui::Button("Log out", ImVec2(-1, 0))) LogOut();
        if (!m_status.empty()) {
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(0.8f, 0.9f, 1.0f, 1.0f), "%s", m_status.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::PopFont();
        ImGui::End();
        const char* hint = "Drag to turn your hero";
        const ImVec2 hs = m_fontSmall->CalcTextSizeA(16.0f * k, FLT_MAX, 0, hint);
        ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2((screen.x - hs.x) * 0.5f, screen.y - 40 * k), IM_COL32(235, 235, 245, 170), hint);
    }

    // A row of colour swatches; returns true when one was picked.
    bool Swatches(const char* id, int& value, int count, const std::function<glm::vec3(int)>& color, const char* firstLabel, float k) {
        bool changed = false;
        ImGui::PushID(id);
        const float start = ImGui::GetCursorPosX();
        for (int c = 0; c < count; ++c) {
            if (c && c % 9 == 0) ImGui::SetCursorPosX(start); // (nine to a row)
            else if (c) ImGui::SameLine(0.0f, 4.0f * k);
            const glm::vec3 rgb = color(c);
            const bool on = value == c;
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, on ? 3.0f * k : 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Border, on ? ImVec4(1.0f, 0.78f, 0.3f, 1.0f) : ImVec4(0.0f, 0.0f, 0.0f, 0.5f));
            ImGui::PushID(c);
            if (ImGui::ColorButton("##c", ImVec4(rgb.r, rgb.g, rgb.b, 1.0f), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(20 * k, 20 * k)))
                value = c, changed = true;
            if (c == 0 && firstLabel && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", firstLabel);
            ImGui::PopID();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
        ImGui::PopID();
        return changed;
    }

    // "< Ponytail >" picker.
    void Stepper(const char* id, int& value, int count, const char* (*name)(int)) {
        ImGui::PushID(id);
        if (ImGui::ArrowButton("##l", ImGuiDir_Left)) value = (value + count - 1) % count;
        ImGui::SameLine();
        if (ImGui::ArrowButton("##r", ImGuiDir_Right)) value = (value + 1) % count;
        ImGui::SameLine();
        ImGui::TextUnformatted(name(value));
        ImGui::PopID();
    }

    void DrawLookEditor(CharacterClass cls, float k) {
        realms::look::Parts p = realms::look::Split(m_draft.look);
        p.style %= realms::client::StyleCount(cls);
        const auto label = [k](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", text);
            ImGui::SameLine(84.0f * k);
        };
        label("Body");
        for (int b = 0; b < realms::look::kBodies; ++b) {
            if (b) ImGui::SameLine();
            if (ImGui::RadioButton(realms::client::BodyName(b), p.body == b)) p.body = b;
        }
        label("Height");
        {
            const int inches = int(std::lround(float(p.height) / 2.54f));
            ImGui::SetNextItemWidth(150.0f * k);
            ImGui::SliderInt("##height", &p.height, realms::look::kHeightMin, realms::look::kHeightMax,
                             std::format("{} cm  ({}' {}\")", p.height, inches / 12, inches % 12).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) p.height = realms::look::kHeightStandard;
        }
        const bool clay = realms::client::HasTemplate(cls, p.body);
        label("Skin");
        if (clay) {
            // Any colour: a few to start from, and a picker for the rest.
            struct Preset {
                const char* name;
                std::uint32_t rgb; // 0: the clay itself
            };
            static const Preset presets[] = {{"Clay", 0},          {"Red", 0xB8443Au},  {"Blue", 0x3F64B8u},
                                             {"Green", 0x4C9A55u}, {"Black", 0x2A2626u}, {"White", 0xECE8E2u}};
            const glm::vec3 clayRgb = realms::client::ClaySkin(cls, p.body);
            const auto unit = [](std::uint32_t c) { return ImVec4(float((c >> 16) & 0xFF) / 255.0f, float((c >> 8) & 0xFF) / 255.0f, float(c & 0xFF) / 255.0f, 1.0f); };
            const std::uint32_t current = p.skin == realms::look::kSkinCustom ? p.skinRgb : 0u;
            for (int i = 0; i < int(std::size(presets)); ++i) {
                if (i) ImGui::SameLine();
                ImGui::PushID(i);
                const ImVec4 c = presets[i].rgb ? unit(presets[i].rgb) : ImVec4(clayRgb.x, clayRgb.y, clayRgb.z, 1.0f);
                const bool on = (presets[i].rgb == 0 && p.skin == 0) || (presets[i].rgb && current == presets[i].rgb);
                if (on) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f * k), ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.8f, 0.35f, 1.0f));
                if (ImGui::ColorButton(presets[i].name, c, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha, ImVec2(26 * k, 26 * k))) {
                    if (presets[i].rgb) p.skin = realms::look::kSkinCustom, p.skinRgb = presets[i].rgb;
                    else p.skin = 0, p.skinRgb = 0;
                }
                if (on) ImGui::PopStyleColor(), ImGui::PopStyleVar();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", presets[i].name);
                ImGui::PopID();
            }
            ImGui::SameLine();
            float rgb[3];
            if (p.skin == realms::look::kSkinCustom) {
                const ImVec4 c = unit(p.skinRgb);
                rgb[0] = c.x, rgb[1] = c.y, rgb[2] = c.z;
            } else if (p.skin > 0) {
                const glm::vec3 c = realms::client::SkinSwatch(cls, p.skin, p.body);
                rgb[0] = c.x, rgb[1] = c.y, rgb[2] = c.z;
            } else {
                rgb[0] = clayRgb.x, rgb[1] = clayRgb.y, rgb[2] = clayRgb.z;
            }
            if (ImGui::ColorEdit3("##skinpick", rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_PickerHueWheel)) {
                const auto byte = [](float v) { return std::uint32_t(std::clamp(int(std::lround(v * 255.0f)), 0, 255)); };
                p.skin = realms::look::kSkinCustom, p.skinRgb = (byte(rgb[0]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[2]);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick any colour");
        } else {
            Swatches("skin", p.skin, realms::look::kSkins, [&](int c) { return realms::client::SkinSwatch(cls, c, p.body); }, "The class's own", k);
        }
        if (clay) {
            label("Mask");
            ImGui::Checkbox("Wear it##mask", &p.mask);
            ImGui::SameLine();
            if (ImGui::Button(m_maskEditor ? "Painting..." : "Paint the mask")) m_maskEditor = true, p.mask = true;
        }
        ImGui::SeparatorText("Gear");
        ImGui::TextDisabled("What you wear and wield is your look.");
        if (!clay) {
            if (realms::client::HasHat(cls)) {
                ImGui::Checkbox(realms::client::HatName(cls), &p.hat);
                ImGui::SameLine();
            }
            ImGui::Checkbox("Cape", &p.cape);
        }
        if (const int styles = realms::client::StyleCount(cls); styles > 1) {
            ImGui::PushID("style");
            if (ImGui::ArrowButton("##prev", ImGuiDir_Left)) p.style = (p.style + styles - 1) % styles;
            ImGui::SameLine();
            if (ImGui::ArrowButton("##next", ImGuiDir_Right)) p.style = (p.style + 1) % styles;
            ImGui::SameLine();
            ImGui::Text("%s", realms::client::StyleName(cls, p.style));
            ImGui::PopID();
        } else {
            ImGui::TextDisabled("Carries: %s", realms::client::StyleName(cls, 0));
        }
        if (ImGui::Button("Surprise me")) { // a random build and skin (keeps the class's gear choices)
            std::uint32_t seed = std::uint32_t(SDL_GetTicks()) * 2654435761u;
            const auto roll = [&](int n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return int(seed % std::uint32_t(n)); };
            p.body = roll(2), p.skin = realms::look::kSkinCustom;
            const float hue = float(roll(360)) / 60.0f, sat = 0.25f + 0.6f * float(roll(100)) / 100.0f, val = 0.25f + 0.7f * float(roll(100)) / 100.0f;
            float r, g, b;
            ImGui::ColorConvertHSVtoRGB(hue / 6.0f, sat, val, r, g, b);
            p.skinRgb = (std::uint32_t(r * 255) << 16) | (std::uint32_t(g * 255) << 8) | std::uint32_t(b * 255);
        }
        // (faces are blank now: no hair, beard or eye colour)
        if (p.skin != realms::look::kSkinCustom) p.hair = p.beard = p.hairColor = 0;
        p.eyes = p.beardColor = 0;
        m_draft.look = realms::look::Join(p);
    }

    // The mask painter: the mask as a 16 x 16 grid; click or drag to paint a square, right-click to pick up
    // a square's colour. Sixteen colours, each one any colour you like. The corners outside the oval don't
    // show on the face (they're shaded here).
    void DrawMaskEditor(float k) {
        using realms::MaskArt;
        MaskArt art = MaskArt::FromHex(m_draft.mask);
        const MaskArt before = art;
        constexpr int N = MaskArt::kSize;
        const float cell = 22.0f * k;
        ImGui::SetNextWindowPos(ImVec2(36 * k, ImGui::GetIO().DisplaySize.y * 0.13f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(cell * N + 250 * k, 0), ImGuiCond_Always);
        bool open = true;
        ImGui::Begin("Paint your mask", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::PushFont(m_fontSmall);
        // --- the grid ---
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##grid", ImVec2(cell * N, cell * N), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool hovered = ImGui::IsItemHovered(), painting = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const auto inOval = [&](int x, int y) {
            const float dx = (float(x) + 0.5f - N * 0.5f) / (N * 0.5f), dy = (float(y) + 0.5f - N * 0.5f) / (N * 0.5f);
            return dx * dx + dy * dy <= 1.08f;
        };
        const auto col32 = [](std::uint32_t c, int a = 255) { return IM_COL32(int(c >> 16) & 255, int(c >> 8) & 255, int(c) & 255, a); };
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                const ImVec2 a(o.x + float(x) * cell, o.y + float(y) * cell), b(a.x + cell, a.y + cell);
                dl->AddRectFilled(a, b, col32(art.palette[art.cell[std::size_t(y * N + x)] & 15]));
                if (!inOval(x, y)) dl->AddRectFilled(a, b, IM_COL32(20, 22, 30, 170));
                dl->AddRect(a, b, IM_COL32(0, 0, 0, 50));
            }
        dl->AddEllipse(ImVec2(o.x + cell * N * 0.5f, o.y + cell * N * 0.5f), ImVec2(cell * N * 0.5f, cell * N * 0.5f), IM_COL32(255, 210, 120, 200), 0.0f, 64, 2.0f * k);
        dl->AddLine(ImVec2(o.x + cell * N * 0.5f, o.y), ImVec2(o.x + cell * N * 0.5f, o.y + cell * N), IM_COL32(255, 255, 255, m_maskMirror ? 60 : 0));
        if (hovered) {
            const ImVec2 m = ImGui::GetMousePos();
            const int x = int((m.x - o.x) / cell), y = int((m.y - o.y) / cell);
            if (x >= 0 && y >= 0 && x < N && y < N) {
                dl->AddRect(ImVec2(o.x + float(x) * cell, o.y + float(y) * cell), ImVec2(o.x + float(x + 1) * cell, o.y + float(y + 1) * cell), IM_COL32(255, 255, 255, 220), 0.0f, 0, 2.0f);
                const auto paint = [&](int px, int py) {
                    if (!m_maskFill) {
                        art.cell[std::size_t(py * N + px)] = std::uint8_t(m_maskColor);
                        return;
                    }
                    const std::uint8_t from = art.cell[std::size_t(py * N + px)]; // fill: the touching squares of the same colour
                    if (from == m_maskColor) return;
                    std::vector<int> stack{py * N + px};
                    while (!stack.empty()) {
                        const int i = stack.back();
                        stack.pop_back();
                        if (art.cell[std::size_t(i)] != from) continue;
                        art.cell[std::size_t(i)] = std::uint8_t(m_maskColor);
                        const int cx = i % N, cy = i / N;
                        if (cx > 0) stack.push_back(i - 1);
                        if (cx < N - 1) stack.push_back(i + 1);
                        if (cy > 0) stack.push_back(i - N);
                        if (cy < N - 1) stack.push_back(i + N);
                    }
                };
                if (painting && (!m_maskFill || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                    paint(x, y);
                    if (m_maskMirror) paint(N - 1 - x, y);
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) m_maskColor = art.cell[std::size_t(y * N + x)]; // pick it up
            }
        }
        // --- beside it: the colours and the tools ---
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("Colours");
        for (int i = 0; i < MaskArt::kColors; ++i) {
            if (i % 4) ImGui::SameLine();
            ImGui::PushID(i);
            const std::uint32_t c = art.palette[std::size_t(i)];
            const bool on = m_maskColor == i;
            if (on) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 3.0f * k), ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.8f, 0.35f, 1.0f));
            if (ImGui::ColorButton("##c", ImVec4(float((c >> 16) & 255) / 255.0f, float((c >> 8) & 255) / 255.0f, float(c & 255) / 255.0f, 1.0f),
                                   ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha, ImVec2(34 * k, 34 * k)))
                m_maskColor = i;
            if (on) ImGui::PopStyleColor(), ImGui::PopStyleVar();
            ImGui::PopID();
        }
        ImGui::Spacing();
        ImGui::TextDisabled("This colour");
        float rgb[3] = {float((art.palette[std::size_t(m_maskColor)] >> 16) & 255) / 255.0f, float((art.palette[std::size_t(m_maskColor)] >> 8) & 255) / 255.0f,
                        float(art.palette[std::size_t(m_maskColor)] & 255) / 255.0f};
        ImGui::SetNextItemWidth(150 * k);
        if (ImGui::ColorPicker3("##pick", rgb, ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoInputs)) {
            const auto byte = [](float v) { return std::uint32_t(std::clamp(int(std::lround(v * 255.0f)), 0, 255)); };
            art.palette[std::size_t(m_maskColor)] = (byte(rgb[0]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[2]);
        }
        ImGui::Checkbox("Mirror", &m_maskMirror);
        ImGui::SameLine();
        ImGui::Checkbox("Fill", &m_maskFill);
        if (ImGui::Button("Paint it all")) std::fill(art.cell.begin(), art.cell.end(), std::uint8_t(m_maskColor));
        ImGui::SameLine();
        if (ImGui::Button("Start over")) art = MaskArt::Default();
        ImGui::TextDisabled("Right-click a square:\npick up its colour");
        if (ImGui::Button("Done", ImVec2(-1, 0))) open = false;
        ImGui::EndGroup();
        ImGui::PopFont();
        ImGui::End();
        if (!(art == before) || m_draft.mask.empty()) m_draft.mask = art.Hex();
        if (!open) m_maskEditor = false;
    }

    // D&D point buy: 27 points, scores 8 to 15. The derived stats below follow.
    void DrawPointBuy(CharacterClass cls, float k) {
        std::uint8_t (&a)[6] = *reinterpret_cast<std::uint8_t(*)[6]>(m_draft.abilities.data());
        const int spent = realms::PointBuySpent(a), left = realms::kPointBuy - spent;
        ImGui::TextColored(left == 0 ? ImVec4(0.6f, 0.95f, 0.62f, 1.0f) : ImVec4(1.0f, 0.84f, 0.4f, 1.0f), "Points left: %d of %d", left, realms::kPointBuy);
        ImGui::SameLine();
        if (ImGui::SmallButton("Class spread")) DraftClassSpread();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The scores that suit a %s", realms::ClassName(cls));
        const realms::Ability key = realms::KeyAbility(cls);
        if (ImGui::BeginTable("buy", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("-", ImGuiTableColumnFlags_WidthFixed, 26 * k);
            ImGui::TableSetupColumn("s", ImGuiTableColumnFlags_WidthFixed, 34 * k);
            ImGui::TableSetupColumn("+", ImGuiTableColumnFlags_WidthFixed, 26 * k);
            ImGui::TableSetupColumn("m", ImGuiTableColumnFlags_WidthStretch, 0.7f);
            for (int i = 0; i < 6; ++i) {
                const auto ab = realms::Ability(i);
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(ab == key ? ImVec4(1.0f, 0.82f, 0.4f, 1.0f) : ImVec4(0.9f, 0.9f, 0.95f, 1.0f), "%s %s", realms::AbilityShort(ab), ab == key ? "*" : "");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s%s", realms::AbilityName(ab), realms::AbilityEffect(ab), ab == key ? "\n* what your attacks roll with" : "");
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(a[i] <= realms::kAbilityMin);
                if (ImGui::Button("-", ImVec2(-1, 0))) --a[i];
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::Text(" %d", int(a[i]));
                ImGui::TableNextColumn();
                const int cost = a[i] < realms::kAbilityBuyMax ? realms::PointBuyCost(a[i] + 1) - realms::PointBuyCost(a[i]) : 99;
                ImGui::BeginDisabled(cost > left);
                if (ImGui::Button("+", ImVec2(-1, 0))) ++a[i];
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const int mod = realms::Mod(a[i]);
                ImGui::TextColored(mod > 0 ? ImVec4(0.6f, 0.95f, 0.62f, 1.0f) : mod < 0 ? ImVec4(1.0f, 0.55f, 0.5f, 1.0f) : ImVec4(0.6f, 0.62f, 0.7f, 1.0f), "%+d", mod);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        realms::Progress pr;
        std::copy(m_draft.abilities.begin(), m_draft.abilities.end(), std::begin(pr.ability));
        const realms::UnitStats st = realms::HeroStats(cls, pr);
        ImGui::SeparatorText("Starting stats");
        ImGui::Text("Health %d    Armor Class %d    To-hit %+d", st.hp, st.ac, st.toHit);
        ImGui::Text("%s %d    Defense %d / %d (magic)    Speed %d", st.magic ? "Magic Attack" : "Phys Attack", st.Attack(), st.physDefense, st.magicDefense, st.speed);
        ImGui::TextDisabled("Move %d   Jump %d   Reach %d", st.move, st.jump, st.range);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Your attacks roll a d20%+d against the target's Armor Class. +2 ability points at levels 4, 8, 12, 16 and 19.", st.toHit);
        ImGui::PopTextWrapPos();
    }

    // Character creation: class on the left, the hero in the middle, name / look / starting stats on the right.
    void DrawCreate(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const bool editing = m_editing >= 0;
        const std::string titleText = editing ? std::format("A new look for {}", m_draft.name) : std::string("Create your hero");
        const char* title = titleText.c_str();
        const ImVec2 ts = m_fontTitle->CalcTextSizeA(60.0f * k, FLT_MAX, 0, title);
        ShadowText(dl, m_fontTitle, 60.0f * k, ImVec2((screen.x - ts.x) * 0.5f, screen.y * 0.035f), IM_COL32(255, 210, 110, 255), title);
        static const ImVec4 classColor[] = {{0.45f, 0.62f, 1.0f, 1}, {1.0f, 0.48f, 0.4f, 1}, {0.75f, 0.55f, 1.0f, 1}, {0.45f, 0.9f, 0.6f, 1}, {1.0f, 0.8f, 0.4f, 1}};
        static const char* role[] = {"Tank  -  melee", "Bruiser  -  melee", "Caster  -  ranged magic", "Skirmisher  -  melee", "Marksman  -  ranged"};
        const int classes = int(CharacterClass::Count);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
        const float top = screen.y * 0.13f, panelW = 380 * k;

        // --- left: the class ---
        ImGui::SetNextWindowPos(ImVec2(36 * k, top), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(panelW, 0));
        ImGui::Begin("##classes", nullptr, flags);
        ImGui::PushFont(m_fontSmall);
        ImGui::SeparatorText(editing ? "Class" : "1   Choose a class");
        ImGui::BeginDisabled(editing); // (a hero keeps their class)
        for (int c = 0; c < classes; ++c) {
            const bool on = m_draft.cls == c;
            ImGui::PushID(c);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, on ? ImVec4(0.26f, 0.21f, 0.12f, 0.95f) : ImVec4(0.09f, 0.105f, 0.16f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_Border, on ? ImVec4(0.96f, 0.68f, 0.22f, 0.9f) : ImVec4(0.45f, 0.52f, 0.75f, 0.22f));
            ImGui::BeginChild("class", ImVec2(-1, ImGui::GetTextLineHeightWithSpacing() * 2.0f + 2.0f * ImGui::GetStyle().WindowPadding.y - 10 * k), true, ImGuiWindowFlags_NoScrollbar);
            ImGui::TextColored(classColor[c], "%s", realms::ClassName(CharacterClass(c)));
            ImGui::SameLine();
            ImGui::TextDisabled("   %s", role[c]);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(kClassBlurb[c]);
            ImGui::PopTextWrapPos();
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemClicked() && !on && !editing) m_draft.cls = c, m_draft.look = m_draft.look & ~realms::Look(0xFF) /* (a new class: its own gear style, hat and cape on; body and skin stay) */, DraftClassSpread();
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        ImGui::PopFont();
        ImGui::End();

        // --- right: name, look, starting stats ---
        const CharacterClass cls = CharacterClass(m_draft.cls);
        ImGui::SetNextWindowPos(ImVec2(screen.x - 36 * k, top), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(panelW, 0));
        ImGui::Begin("##details", nullptr, flags);
        ImGui::PushFont(m_fontSmall);
        ImGui::SeparatorText(editing ? "Name" : "2   Name");
        ImGui::SetNextItemWidth(-1);
        ImGui::BeginDisabled(editing);
        if (ImGui::IsWindowAppearing() && !editing) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##name", "Your hero's name", &m_draft.name, ImGuiInputTextFlags_CharsNoBlank);
        ImGui::EndDisabled();
        ImGui::Spacing();
        if (ImGui::BeginTabBar("create")) {
            const auto tab = [&](const char* name, int index) {
                const bool open = ImGui::BeginTabItem(name, nullptr, (m_testCreate && m_cmdCreateTab == index && ImGui::IsWindowAppearing()) ? ImGuiTabItemFlags_SetSelected : 0);
                if (open) m_createTab = index;
                return open;
            };
            if (tab("  3   Look  ", 0)) {
                DrawLookEditor(cls, k);
                ImGui::EndTabItem();
            } else {
                m_maskEditor = false;
            }
            if (!editing && tab("  4   Abilities  ", 1)) {
                DrawPointBuy(cls, k);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopFont();
        ImGui::End();

        if (m_maskEditor) DrawMaskEditor(k);

        // --- bottom: back / create ---
        const std::string clean = realms::CleanName(m_draft.name);
        const bool affordable = realms::ValidPointBuy(*reinterpret_cast<const std::uint8_t(*)[6]>(m_draft.abilities.data()));
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - 30 * k), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::Begin("##create", nullptr, flags | ImGuiWindowFlags_NoBackground);
        ImGui::PushFont(m_fontBody);
        const bool canBack = true;
        if (canBack) {
            if (ImGui::Button("Back", ImVec2(130 * k, 0)) || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !m_maskEditor)) {
                m_creating = false, m_editing = -1, m_status.clear();
                m_heroListShown = true;
            }
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(clean.empty() || !affordable || m_waiting);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.48f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.58f, 0.18f, 1.0f));
        const std::string label = editing         ? std::string("Keep this look")
                                  : clean.empty() ? std::string("Give your hero a name")
                                                  : std::format("Create {} the {}", clean, realms::ClassName(cls));
        const bool create = ImGui::Button(label.c_str(), ImVec2(380 * k, 0)) || (!clean.empty() && affordable && !m_waiting && ImGui::IsKeyPressed(ImGuiKey_Enter));
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
        if (!m_status.empty()) {
            ImGui::PushFont(m_fontSmall);
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.5f, 1.0f), "%s", m_status.c_str());
            ImGui::PopFont();
        }
        ImGui::PopFont();
        ImGui::End();
        const char* hint = "Drag to turn your hero";
        const ImVec2 hs = m_fontSmall->CalcTextSizeA(16.0f * k, FLT_MAX, 0, hint);
        ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2((screen.x - hs.x) * 0.5f, screen.y - 112 * k), IM_COL32(235, 235, 245, 170), hint);
        if (create && !clean.empty() && !m_waiting) { // to the server; its answer (the new list) closes this screen
            m_draft.name = clean;
            m_status.clear();
            if (editing) SendHeroLook(m_editing, m_draft.look, realms::MaskArt::FromHex(m_draft.mask));
            else SendCreateHero(m_draft);
        }
    }

    // ======================================================================================
    // Settings: last name, class, server
    // ======================================================================================
    void LoadSettings() {
        std::ifstream in(UserDir() / "settings.json");
        if (!in) return;
        try {
            m_settings = json::parse(in);
            m_name = m_settings.value("name", m_name);
            m_class = std::clamp(m_settings.value("class", m_class), 0, int(CharacterClass::Count) - 1);
            m_address = m_settings.value("server", m_address);
            m_look = m_settings.value("look", realms::Look(0));
            m_account = m_settings.value("account", std::string());
            m_rememberAccount = m_settings.value("rememberAccount", true);
            // Heroes from before accounts were listed here: kept only to send their looks up (see ReadHeroes).
            m_oldHeroes.clear();
            if (m_settings.contains("heroes") && m_settings["heroes"].is_array())
                for (const json& h : m_settings["heroes"]) {
                    Hero hero{h.value("name", std::string()), std::clamp(h.value("class", 0), 0, int(CharacterClass::Count) - 1), h.value("look", realms::Look(0)), {}};
                    if (h.contains("abilities") && h["abilities"].is_array() && h["abilities"].size() == 6)
                        for (std::size_t a = 0; a < 6; ++a) hero.abilities[a] = std::uint8_t(std::clamp(h["abilities"][a].get<int>(), 0, 20));
                    hero.mask = h.value("mask", std::string());
                    if (!hero.name.empty()) m_oldHeroes.push_back(hero);
                }
            else if (m_settings.contains("name")) m_oldHeroes.push_back({m_name, m_class, m_look}); // (from before there was a list)
            if (m_account.empty() && !m_oldHeroes.empty()) m_account = realms::CleanAccount(m_name); // (first time with accounts: a hero's name claims it)
        } catch (...) {
            m_settings = json::object();
        }
    }
    void SaveSettings() {
        if (!m_settings.is_object()) m_settings = json::object();
        m_settings["name"] = m_name;
        m_settings["class"] = m_class;
        m_settings["server"] = m_address;
        m_settings["look"] = m_look;
        m_settings["rememberAccount"] = m_rememberAccount;
        if (m_rememberAccount && !m_account.empty()) m_settings["account"] = m_account;
        else m_settings.erase("account");
        if (m_realm != m_home && !m_discoveredValley.empty()) { // (down in the crypt: the valley's map is the one kept)
            std::string bits(m_discoveredValley.size(), '0');
            for (std::size_t i = 0; i < bits.size(); ++i) bits[i] = m_discoveredValley[i] ? '1' : '0';
            if (!m_mapOwner.empty()) m_settings["discovered"][m_mapOwner] = bits;
        } else if (!m_discovered.empty() && !m_mapOwner.empty()) { // the map found so far, kept per character name (and zone)
            std::string bits(m_discovered.size(), '0');
            for (std::size_t i = 0; i < bits.size(); ++i) bits[i] = m_discovered[i] ? '1' : '0';
            m_settings["discovered"][m_mapOwner] = bits;
        }
        std::ofstream out(UserDir() / "settings.json");
        out << m_settings.dump(1);
        m_discoveredDirty = false;
        m_discoveredSaved = m_clock;
    }
    void LoadDiscovered() { // (when we enter the realm as m_name)
        m_discovered.assign(std::size_t(realms::Zone::kCols * realms::Zone::kRows), 0);
        m_mapOwner = m_home == realms::Realm::Valley ? m_name : m_name + "@" + realms::ZoneKey(m_home); // (each zone its own map)
        m_discoveredAt = {-99, -99};
        if (m_settings.is_object() && m_settings.contains("discovered") && m_settings["discovered"].contains(m_mapOwner)) {
            const std::string bits = m_settings["discovered"][m_mapOwner].get<std::string>();
            for (std::size_t i = 0; i < bits.size() && i < m_discovered.size(); ++i) m_discovered[i] = bits[i] == '1';
        }
    }

private:
    World m_world;
    realms::Zone m_zone;
    State m_state = State::Login;
    std::string m_status;

    // network
    ENetHost* m_host = nullptr;
    ENetPeer* m_peer = nullptr;
    std::uint16_t m_myId = 0;
    std::uint32_t m_seq = 0, m_lastSnapshotTick = 0;
    double m_serverTick = 0.0;
    float m_inputClock = 0.0f, m_connectTimer = 0.0f, m_netClock = 0.0f;
    std::uint64_t m_bytesIn = 0, m_bytesOut = 0;
    int m_snapshots = 0;
    float m_kbIn = 0, m_kbOut = 0, m_snapRate = 0, m_lastCorrection = 0, m_maxCorrection = 0, m_testLog = 0;

    // players
    realms::MoveState m_me;
    std::deque<realms::MoveInput> m_pending;
    glm::vec2 m_correction{0.0f};
    std::map<std::uint16_t, Avatar> m_avatars;

    // camera + ui
    Entity m_cameraEntity;
    glm::vec3 m_camFocus{0.0f};
    bool m_camInit = false;
    float m_zoom = 30.0f, m_orbit = 0.0f, m_clock = 0.0f;
    std::vector<PartyMember> m_party;
    std::uint16_t m_partyLeader = 0;
    struct Invite {
        std::uint16_t from = 0;
        std::string name;
        float time = 0.0f;
    } m_invite;
    std::string m_lastWhisper, m_socialFilter;
    std::vector<std::string> m_cmdSay;
    float m_sayClock = 0.0f;
    std::deque<ChatLine> m_chat;
    std::string m_chatLine;
    bool m_chatOpen = false, m_focusChat = false, m_showNet = false;

    // settings
    std::string m_name = "Wanderer", m_address = "127.0.0.1";
    int m_class = 0;

    // command line
    std::string m_cmdName, m_cmdClass, m_cmdConnect, m_cmdAccount, m_cmdPassword, m_shotPath;
    bool m_testCreate = false;
    int m_cmdCreateTab = 0;
    bool m_gatherTest = false, m_viewCrypt = false;
    int m_viewInside = 0, m_enterTest = 0; // test: go into this building and stay
    float m_craftWait = 2.0f;
    bool m_cryptKeyed = false;
    std::optional<realms::Look> m_cmdLook; // (test: --look)
    bool m_autopilot = false, m_walkSouth = false, m_noRender = false, m_shotTaken = false, m_takeShot = false;
    float m_shotAt = 0.0f;
    std::string m_view;

    // the look: ambience, regions, minimap, test tour
    Entity m_bedMeadow, m_bedForest, m_bedRiver, m_bedMusic;
    float m_ambienceVolume = 1.0f;
    realms::Region m_region = realms::Region::Count, m_regionCandidate = realms::Region::Count;
    float m_regionHold = 0.0f, m_bannerTime = 99.0f;
    std::string m_bannerText;

    // monsters and battles
    std::map<std::uint16_t, MonsterView> m_monsters;
    std::map<std::uint16_t, BattleView> m_battles;
    std::uint16_t m_myBattle = 0, m_inBattleUi = 0;
    bool m_hunt = false, m_shotOnBattle = false, m_shotSwirl = false, m_viewArena = false;
    std::shared_ptr<Mesh> m_dotMesh;
    MaterialRef m_dotMat;

    // the battle screen
    realms::BattleMirror m_fight; // our copy of the battle we're in
    realms::AutoBattler m_auto;   // plays it in test mode
    float m_actCooldown = 0.0f, m_turnFlash = 9.0f, m_shotBattleDelay = 9.0f;
    bool m_wantEndTurn = false, m_wantPotion = false, m_wantEscape = false;
    int m_wantSkill = -1, m_skillAim = -1; // a class ability asked for; one waiting for its target
    struct Callout { std::string text; int tile = -1; float age = 0.0f; } m_callout;
    bool m_facing = false;        // choosing which way to face (ends the turn)
    realms::Progress m_progress;  // our level, experience, stat points
    std::uint32_t m_xpNext = 50;
    bool m_showSheet = false;
    // which map we are on (the valley, or the crypt under its ruins)
    realms::Realm m_realm = realms::Realm::Valley, m_realmWant = realms::Realm::Valley;
    glm::vec2 m_realmAt{0.0f};
    bool m_realmPending = false, m_chestKey = false, m_cryptTest = false, m_cryptDone = false, m_viewRoot = false;
    std::vector<std::uint8_t> m_discoveredValley; // (the surface's map, while underground)
    realms::Realm m_home = realms::Realm::Valley; // the zone our server runs (the valley or the Darkwood)
    // the private link (Secure.h), and the server keys we know (settings.json "servers": address -> key)
    realms::secure::KeyPair m_once;
    realms::secure::Session m_session;
    std::string m_linkHost, m_linkAddr;
    std::string m_untrustedAddr, m_untrustedKey; // a server whose key changed (the player may trust it)
    std::string m_trustAddr, m_trustKey;         // ...and did
    // on the road to the other zone
    bool m_travelling = false, m_travelTest = false, m_viewDark = false, m_viewSand = false, m_viewTomb = false;
    realms::crypto::Salt m_ticket{};
    realms::Realm m_travelTo = realms::Realm::Valley;
    float m_travelClock = 0.0f;
    int m_travelHops = 0;
    // buildings to go inside, resources to gather
    realms::Place m_place = realms::Place::World, m_placeWant = realms::Place::World;
    std::unique_ptr<realms::client::Interior> m_interior;
    float m_placeFade = 0.0f, m_gatherWait = 0.0f, m_enterWait = 0.0f, m_leaveWait = 0.0f;
    int m_placeFadeDir = 0, m_smithTab = 0;
    std::vector<std::uint8_t> m_shopStock; // the shop's shelves (Msg::Shop)
    float m_shopRestock = 0.0f;            // seconds to its next restock
    int m_sellJunk = 0, m_shopBuys = 0;
    Options m_opt;
    Entity m_sun;                  // the zone's sun (and, at night, moon)
    Environment m_dayEnv;          // the zone's light by day (UpdateDaylight)
    LightComponent m_sunDay;
    std::vector<Entity> m_lamps;   // by the doors: lit at night
    std::int64_t m_clockOffset = 0; // the server's clock minus ours
    float m_autoStuck = 0.0f, m_autoSidestep = 0.0f, m_autoSide = 1.0f; // (the autopilot: getting round things)
    struct WorldBossView {
        int phase = 0; // 0 none, 1 coming, 2 up
        glm::vec2 pos{0.0f};
        float seconds = 0.0f; // left (to rising, or to leaving) when it was sent
        int hp = 0, maxHp = 0, fighting = 0;
        double at = 0.0;      // when it was sent (ImGui::GetTime)
    } m_wb;
    float m_hourFixed = -1.0f;
    bool m_loginSettings = false;
    struct TipNote { std::string id, text; };
    std::vector<TipNote> m_tips;                  // waiting to be shown (the first is up)
    std::set<std::string> m_tipsSeen, m_tipQueued;
    float m_tipClock = 0.0f, m_playingSince = 0.0f;
    struct QuestHeld { realms::QuestState state = realms::QuestState::Open; int count = 0; };
    std::vector<QuestHeld> m_quests = std::vector<QuestHeld>(static_cast<std::size_t>(realms::QuestCount())); // by quest id (Msg::Quests)
    bool m_talking = false, m_questLog = false, m_questTest = false, m_questLook = false, m_escUsed = false; // (talking: to the quest-giver)
    int m_questTalks = 0;
    float m_questWait = 0.0f, m_questClose = 0.0f;
    std::vector<Entity> m_nodeEntities;
    std::vector<std::uint8_t> m_nodeGone;
    MaterialRef m_oreMaterial;
    // health between battles, the inn
    int m_hp = 1, m_hpMax = 1, m_potions = 0;
    float m_xpLostAt = -100.0f;
    float m_potionWait = 0.0f, m_sleep = 0.0f;
    bool m_slept = false;
    // the account, its heroes (from the server), and the creation screen
    std::string m_account, m_password, m_password2, m_accountName, m_confirm;
    bool m_rememberAccount = true, m_makeAccount = false, m_waiting = false, m_heroListShown = false;
    int m_loginMode = 0; // 0 log in, 1 create account
    bool m_loginModeSet = false;
    bool m_autoPlay = false, m_autoMade = false, m_stopAtHeroes = false; // (tests)
    std::vector<Hero> m_oldHeroes;               // the list this computer kept before accounts
    std::set<std::string> m_lookSent;
    int m_editing = -1;                          // changing this hero's look (-1: making a new one)
    std::vector<Hero> m_heroes;
    int m_hero = -1;
    Hero m_draft;
    bool m_creating = false;
    realms::Look m_look = 0;
    realms::MaskArt m_mask = realms::MaskArt::Default(); // the hero we play's mask (sent with Hello)
    std::string m_previewMask;                           // the art on the preview's mask now
    bool m_maskEditor = false;                           // the mask painter is open
    int m_maskColor = 1;                                 // the colour being painted with
    bool m_maskMirror = true, m_maskFill = false;
    float m_maskBlend = 0.0f; // the camera's way in to the face while painting
    std::array<std::uint8_t, 6> m_abilities{}; // the chosen hero's bought scores (the server's word wins)
    int m_createTab = 0;
    Entity m_preview, m_previewModel;
    std::int64_t m_previewKey = -1;
    int m_previewClass = -1;
    float m_faceBlend = 0.0f;
    float m_previewYaw = 0.0f, m_previewCheer = 0.0f;
    int m_menuTab = 0;
    std::unique_ptr<realms::client::Doll> m_doll; // the hero shown in the inventory
    bool m_dollShown = false;                      // the inventory is open (this frame)
    bool m_menuTabPending = false, m_newLoot = false;
    json m_settings = json::object();
    std::vector<std::uint8_t> m_discovered; // per hex: have we been near it?
    realms::HexCoord m_discoveredAt{-99, -99};
    bool m_discoveredDirty = false;
    float m_discoveredSaved = 0.0f;
    std::string m_mapOwner;
    float m_levelUpAt = 0.0f, m_spendWait = 0.0f, m_itemWait = 0.0f;
    realms::Gear m_gear; // gold, equipment, bag
    struct LootLine {
        std::string text;
        ImU32 color;
    };
    std::vector<LootLine> m_loot;
    float m_lootTime = 99.0f;
    float m_viewYaw = 0.0f;      // how far the world view is turned (Q / E, right-drag)
    glm::vec2 m_mePrev{0.0f};    // where we were one movement step ago
    bool m_pickTest = false, m_shotOnTurn = false, m_escapeTest = false; // tests
    float m_pickWait = 0.0f;
    int m_picks = 0, m_pickMisses = 0, m_myTurns = 0;
    int m_turnsSeen = 0;
    std::string m_hoverInfo;
    std::unique_ptr<BattleArena> m_arena;
    std::uint16_t m_arenaBattle = 0, m_swirlBattle = 0;
    float m_arenaExit = -1.0f; // >= 0: seconds until we swirl back to the world
    float m_swirl = 0.0f;      // 0 = clear, 1 = the screen is covered
    int m_swirlDir = 0;
    float m_camYaw = 0.0f, m_camPitch = glm::radians(44.0f), m_camDist = 30.0f;
    bool m_showMap = true;
    std::vector<realms::HexCoord> m_tourPath;
    std::size_t m_tourStop = 0;
    glm::vec2 m_tourLast{0.0f};
    float m_tourStuck = 0.0f;
};

int main(int argc, char** argv) {
    try {
        SetLogFile((UserDir() / "realms.log").string());
        ApplicationDesc desc;
        desc.window.title = "Ember Realms";
        desc.window.width = 1280;
        desc.window.height = 720;
        RealmsClient game(desc, argc, argv);
        return game.Run();
    } catch (const std::exception& e) {
        EMBER_ERROR("Fatal: {}", e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ember Realms", e.what(), nullptr);
        return 1;
    }
}
