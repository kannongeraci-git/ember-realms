// Gearpaw - a 3D side-scroller made with the Ember engine (first playable).
//
// Gearpaw, a steampunk tinkering monkey with a mechanical arm, sets out from Mossy Hollow across the
// broken causeway to the Old Workshop. The world is 3D, but play happens on one plane (z = 0) seen
// from the side.
//
//   Mossy Hollow - the village: Croak Elder (apothecary), the Gator Smith (armsmith), the Elemental Elf
//   The Causeway - gaps, stepping pillars, a moving platform, Rust Crawlers
//   The Yard     - the Rust Brute (block its charge with the shield, then punch), and the workshop door
//
// Real art: Gearpaw and the three villagers (Meshy models). Everything else is a placeholder made of
// boxes and spheres: ground, houses, trees, enemies, gears, the arm's punch and shield effects.
//
// Controls: A/D or arrows move, Space/W jump, J or left click punch, K or right click (hold) shield,
//           E talk, Esc pause, F11 full screen.
//
// Command line (testing): --start (skip the title), --playtest (a bot plays the level), --fixed-step,
//   --no-render, --frames N, --shot file.ppm, --shot-at SECONDS, --at X (start at x = X), --talk N

#include <ember/Ember.h>

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

using namespace ember;
using json = nlohmann::json;

namespace {

// --- Tuning --------------------------------------------------------------------------------
constexpr const char* kBuild = "build 2026-12-11 r8"; // shown on the title and pause screens
constexpr float kRunSpeed = 6.0f;
constexpr float kShieldSpeed = 2.0f;   // walking behind the shield
constexpr float kAccelGround = 16.0f, kAccelAir = 7.0f;
constexpr float kJumpSpeed = 6.0f;     // ~1.8 m high, ~1.2 s in the air
constexpr float kAirSpeed = 3.5f;      // sideways speed cap in the air: jumps cover ~4 m, matching the jump clip
constexpr float kCoyoteTime = 0.12f;   // can still jump just after running off a ledge
constexpr float kJumpBuffer = 0.15f;   // a jump pressed just before landing still happens
constexpr int kMaxHearts = 5;
constexpr float kInvulnerable = 1.2f;
constexpr float kComboWindow = 0.3f;   // after a combo hit ends, this long to press again for the next one
constexpr float kComboRest = 0.25f;    // pause after the finisher before a new combo can start
constexpr float kKillY = -8.0f;
constexpr float kGoalX = 123.0f;

constexpr float kHeroHeight = 1.0f;    // Gearpaw is a kid: ~37% shorter than the adult villagers (1.35-1.75 m)
constexpr float kRiggedHeight = 1.9f;  // the rigged Gearpaw.glb is authored 1.9 m tall (static models are 1 m)
// Gearpaw's clips (all from the Meshy export in Gearpaw.glb; Meshy skeleton template).
constexpr const char* kClipWalk = "Walking";      // also the idle stance: held at 0.0 s (feet together)
constexpr const char* kClipRun = "Running";
constexpr float kClipWalkSpeed = 1.3f * kHeroHeight / 1.6f; // m/s each clip looks right at for his size
constexpr float kClipRunSpeed = 5.2f * kHeroHeight / 1.6f;  // (sets the playback rate, so feet don't slide)
constexpr const char* kClipGuard = "Punch_Combo_4"; // ends in a guard pose: held while shielding in place
constexpr float kGuardClipTime = 3.2f;
constexpr const char* kClipJump = "Jump_Over_Obstacle_2";
// Ledge hang (clip authored for Gearpaw: tools/author_hang.py). Grip = his right hand in that pose, model units.
constexpr const char* kClipHang = "Hang_Right_Arm";
constexpr glm::vec3 kHangGripModel{-0.374f, 2.181f, 0.505f}; // reaching up and forward, toward the ledge
constexpr float kHangTilt = 3.0f;      // degrees: body leans back a touch from the wall
constexpr float kHangWallGap = 0.3f;   // capsule centre to the wall while hanging
constexpr float kClimbTime = 0.45f;
constexpr float kJumpClipFrom = 0.08f, kJumpClipRate = 0.68f; // stretched over the ~1.2 s jump

// Attacks: each plays the striking part of a Meshy clip (from..to, at `rate`), and lands at clip time `hitAt`.
// The hit box sits `reach` metres in front of Gearpaw at `height`; `knock` pushes the enemy, `lunge` steps him in.
struct AttackMove {
    const char* name;
    const char* clip;
    float from, to, rate, hitAt;
    int damage;
    float reach, height, knock, lunge;
    float Duration() const { return (to - from) / rate; }
    float HitTime() const { return (hitAt - from) / rate; }
};
// Tap punch up to three times: jab -> swing -> finisher (the finisher hits twice as hard).
constexpr AttackMove kCombo[] = {
    {"Gear Jab", "Punch_Pose", 1.45f, 2.40f, 3.0f, 2.15f, 1, 0.75f, 0.45f, 7.0f, 1.5f},
    {"Piston Swing", "Right_Hand_Sword_Slash", 0.15f, 0.95f, 2.0f, 0.50f, 1, 0.9f, 0.45f, 8.0f, 2.0f},
    {"Boiler Breaker", "Charged_Slash", 0.0f, 1.0f, 1.8f, 0.58f, 2, 1.0f, 0.45f, 12.0f, 3.0f},
};
constexpr int kComboLength = int(std::size(kCombo));
// Punch in mid-air: Ground Pound. Hangs fist-down until landing, then hits everything around him.
constexpr AttackMove kSlam = {"Ground Pound", "Jumping_Punch", 1.3f, 2.3f, 1.6f, 1.62f, 2, 1.7f, 0.3f, 9.0f, 0.0f};
constexpr float kHeroTurn = 70.0f;     // degrees: three-quarter view so the face stays visible

glm::quat Yaw(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0, 1, 0)); }
glm::quat Roll(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0, 0, 1)); }

std::string FormatTime(float seconds) {
    const int s = int(seconds);
    return std::format("{}:{:02}", s / 60, s % 60);
}

std::filesystem::path UserDir() {
    static std::filesystem::path dir = [] {
        char* p = SDL_GetPrefPath("Ember", "Gearpaw");
        std::filesystem::path d = p ? std::filesystem::path(p) : fs::ExecutableDir();
        SDL_free(p);
        return d;
    }();
    return dir;
}

// --- Game components ----------------------------------------------------------------------
struct GearComponent {
    glm::vec3 base{0.0f};
    float phase = 0.0f;
};
struct EnemyComponent {
    enum class Kind { Crawler, Brute, Drone } kind = Kind::Crawler;
    float minX = 0, maxX = 0, speed = 1.5f, dir = 1.0f, y = 0.0f;
    int hp = 2, damage = 1;
    float hurtTimer = 0.0f;     // red flash after a hit
    float stunTimer = 0.0f;     // brute: dazed after hitting the shield
    float windup = 0.0f;        // brute: telegraph before a charge
    float charge = 0.0f;        // brute: seconds of charge left
    float cooldown = 0.0f;      // brute: between charges
    float push = 0.0f;          // knock-back velocity (x)
    float size = 1.0f;          // visual scale
    float fireTimer = 1.5f;     // drone: seconds until the next bolt
};
struct CheckpointComponent {
    int index = 0;
    bool lit = false;
};
struct MovingPlatform {
    float minX = 0, maxX = 0, period = 6.0f;
};
struct NpcComponent {
    int id = 0;
    float baseYaw = 0.0f;
};
struct CrateComponent {
    int gears = 2;
};
struct BananaComponent {
    glm::vec3 base{0.0f};
    float phase = 0.0f;
};
struct VentComponent {
    float period = 4.0f, offset = 0.0f, on = 1.2f; // blasts for `on` seconds every `period`
    bool wasOn = false;
};
struct BoltComponent {
    glm::vec3 vel{0.0f};
    float life = 4.0f;
    bool friendly = false; // reflected by the shield: now it hurts drones
};
struct CloudComponent {
    float speed = 0.3f;
};
struct BirdComponent {
    float speed = 3.0f, phase = 0.0f;
};
struct TimedDestroy {
    float seconds = 1.0f;
};

struct Npc {
    std::string name, role;
    std::vector<std::string> lines;
};

} // namespace

// ==========================================================================================
class Gearpaw final : public Application {
public:
    Gearpaw(ApplicationDesc desc, int argc, char** argv) : Application(std::move(desc), argc, argv) {
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--start") == 0) m_skipTitle = true;
            if (std::strcmp(argv[i], "--playtest") == 0) m_playtest = m_skipTitle = true;
            if (std::strcmp(argv[i], "--no-render") == 0) m_noRender = true;
            if (i + 1 < argc && std::strcmp(argv[i], "--shot-at") == 0) m_shotAt = float(std::atof(argv[i + 1]));
            if (i + 1 < argc && std::strcmp(argv[i], "--shot") == 0) m_shotPath = argv[i + 1];
            if (i + 1 < argc && std::strcmp(argv[i], "--at") == 0) m_startX = float(std::atof(argv[i + 1])), m_skipTitle = true;
            if (i + 1 < argc && std::strcmp(argv[i], "--talk") == 0) m_previewTalk = std::atoi(argv[i + 1]), m_skipTitle = true;
            if (i + 1 < argc && std::strcmp(argv[i], "--pose") == 0) m_previewPose = argv[i + 1]; // punch|shield
            if (i + 1 < argc && std::strcmp(argv[i], "--clip") == 0) m_previewClip = argv[i + 1], m_skipTitle = true;
            if (i + 1 < argc && std::strcmp(argv[i], "--shot-every") == 0) m_shotEvery = std::atoi(argv[i + 1]);
            if (i + 1 < argc && std::strcmp(argv[i], "--yaw") == 0) m_previewYaw = float(std::atof(argv[i + 1]));
        }
    }

protected:
    enum class State { Title, Playing, Talking, Paused, Won };

    // --------------------------------------------------------------------------------------
    void OnInit() override {
        SetQuitOnEscape(false);
        LoadSettings();
        if (m_settings.fullscreen) GetWindow().SetFullscreen(true);
        Audio::SetMasterVolume(m_settings.volume);
        InitUi();
        Renderer::SetShadowMapSize(2048);

        m_world.AddSystem(SystemPhase::Update, "Gears", [](World& w, float) {
            const float t = float(w.Time());
            for (auto [e, tr, g] : w.View<TransformComponent, GearComponent>().each()) {
                tr.local.position = g.base + glm::vec3(0.0f, 0.12f * std::sin(t * 2.5f + g.phase), 0.0f);
                tr.local.rotation = Yaw(t * 120.0f + g.phase * 40.0f);
            }
        });
        m_world.AddSystem(SystemPhase::FixedUpdate, "Platforms", [](World& w, float) {
            const float t = float(w.Time());
            for (auto [e, tr, p] : w.View<TransformComponent, MovingPlatform>().each()) {
                const float s = 0.5f - 0.5f * std::cos(t * glm::two_pi<float>() / p.period); // ease at both ends
                tr.local.position.x = p.minX + (p.maxX - p.minX) * s;
            }
        });
        m_world.AddSystem(SystemPhase::LateUpdate, "TimedDestroy", [](World& w, float dt) {
            for (auto [e, td] : w.View<TimedDestroy>().each())
                if ((td.seconds -= dt) <= 0.0f) w.DestroyEntity(Entity(e, &w));
        });

        BuildLevel();
        if (m_skipTitle) StartGame();
        else EnterTitle();
        if (m_previewTalk >= 0) BeginTalk(m_previewTalk);
    }

    void OnShutdown() override {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }

    void OnEvent(const SDL_Event& e) override { ImGui_ImplSDL2_ProcessEvent(&e); }

    void OnFixedUpdate(float dt) override {
        if (m_state == State::Paused || m_hitStop > 0.0f) return; // hit-stop freezes the world for a beat
        m_world.FixedUpdate(dt);
        if (m_hang != Hang::None && m_state == State::Playing) HoldOnLedge();
        // Side-scroller: keep the hero on the play plane (pushes and slopes can nudge it off).
        if (m_player.Valid() && std::abs(m_player.Local().position.z) > 0.02f) {
            glm::vec3 p = m_player.Local().position;
            p.z = 0.0f;
            m_world.GetPhysics().Teleport(m_player, p, glm::quat(1, 0, 0, 0));
        }
    }

    void OnUpdate(float dt) override {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ImGui::GetIO().FontGlobalScale = std::clamp(float(GetWindow().Height()) / 900.0f, 0.7f, 1.6f);

        if (Input::WasKeyPressed(SDL_SCANCODE_F11)) {
            m_settings.fullscreen = !GetWindow().IsFullscreen();
            GetWindow().SetFullscreen(m_settings.fullscreen);
            SaveSettings();
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE)) {
            if (m_state == State::Playing) SetState(State::Paused);
            else if (m_state == State::Paused) SetState(State::Playing);
            else if (m_state == State::Talking) EndTalk();
            else if (m_state == State::Won) EnterTitle();
            else if (m_state == State::Title) Quit();
        }

        m_messageTimer = std::max(0.0f, m_messageTimer - dt);
        m_flash = std::max(0.0f, m_flash - dt * 2.5f);
        m_comboTextTimer = std::max(0.0f, m_comboTextTimer - dt);
        // Hit-stop: the game pauses for a few frames on big hits (UI and camera shake keep going).
        const float realDt = dt;
        if (m_hitStop > 0.0f) {
            m_hitStop -= realDt;
            dt = 0.0f;
        }
        m_shake = std::max(0.0f, m_shake - realDt * 3.0f);

        switch (m_state) {
            case State::Title: UpdateTitle(dt); break;
            case State::Playing: UpdatePlaying(dt); break;
            case State::Talking: UpdateTalking(dt); break;
            case State::Won:
                if (Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasKeyPressed(SDL_SCANCODE_SPACE)) Restart();
                break;
            case State::Paused: break;
        }
        if (m_state != State::Paused) {
            UpdateEnemies(m_state == State::Playing ? dt : 0.0f);
            UpdateNpcs(dt);
            AnimateHero(dt);
            UpdateCamera(realDt);
            UpdateWorldBits(dt);
        }
        if (m_state == State::Paused) m_world.RefreshTransforms();
        else m_world.Update(dt);

        if (m_shotAt > 0.0f) {
            m_shotClock += dt;
            if (!m_shotTaken && m_shotClock >= m_shotAt) m_shotTaken = m_takeShot = true;
        }
        DrawUi();
        if (m_noRender) ImGui::EndFrame();
    }

    void OnRender(float) override {
        Renderer::BeginFrame();
        m_world.Render(GetWindow().AspectRatio());
    }

    void OnPostRender() override {
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (m_shotEvery > 0 && !m_shotPath.empty() && ++m_frameNo % m_shotEvery == 0) { // frame sequences for previews
            std::string p = m_shotPath;
            p.insert(p.rfind('.'), std::format("_{:03}", m_shotIndex++));
            Renderer::SaveScreenshot(p, GetWindow().Width(), GetWindow().Height());
        }
        if (m_takeShot && !m_shotPath.empty()) {
            m_takeShot = false;
            Renderer::SaveScreenshot(m_shotPath, GetWindow().Width(), GetWindow().Height());
        }
    }

    // ======================================================================================
    // Level building (placeholders: boxes and spheres)
    // ======================================================================================
    MaterialRef Mat(const char* name, glm::vec4 color, float roughness, float metallic = 0.0f, glm::vec3 emissive = {}) {
        auto m = Material::CreateLit(name);
        m->Set("u_BaseColor", color);
        m->Set("u_Roughness", roughness);
        m->Set("u_Metallic", metallic);
        if (emissive != glm::vec3(0.0f)) m->Set("u_Emissive", emissive);
        return m;
    }

    Entity Box(const char* name, glm::vec3 center, glm::vec3 size, const MaterialRef& mat, bool solid = true, Entity parent = {}) {
        Entity e = m_world.CreateEntity(name, parent);
        e.Local().position = center;
        e.Local().scale = size;
        e.Add<MeshRendererComponent>(m_cube, mat);
        if (solid) e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        return e;
    }
    Entity Ball(const char* name, glm::vec3 center, glm::vec3 size, const MaterialRef& mat, Entity parent = {}) {
        Entity e = m_world.CreateEntity(name, parent);
        e.Local().position = center;
        e.Local().scale = size;
        e.Add<MeshRendererComponent>(m_ball, mat);
        return e;
    }

    // A walkable strip of land on the play plane: grass top, earth below, from x0 to x1.
    void Ground(float x0, float x1, float top, float depth = 7.0f) {
        const float cx = (x0 + x1) * 0.5f, w = x1 - x0;
        Box("Earth", {cx, top - depth * 0.5f - 0.15f, -1.0f}, {w, depth, 7.0f}, m_earth);
        Box("Grass", {cx, top - 0.15f, -1.0f}, {w + 0.1f, 0.3f, 7.1f}, m_grass);
        m_groundTops.push_back({x0, x1, top});
    }
    void Pillar(float x, float top, float width = 2.0f) { // a stone pillar rising out of the pit
        Box("Pillar", {x, top - 5.0f, 0.0f}, {width, 10.0f, 2.4f}, m_stone);
        Box("PillarCap", {x, top - 0.1f, 0.0f}, {width + 0.2f, 0.2f, 2.6f}, m_mossStone, false);
        m_groundTops.push_back({x - width * 0.5f, x + width * 0.5f, top});
    }
    void Ledge(float x, float top, float width) { // a floating wooden ledge
        Box("Ledge", {x, top - 0.2f, 0.0f}, {width, 0.4f, 1.6f}, m_wood);
        m_groundTops.push_back({x - width * 0.5f, x + width * 0.5f, top});
    }

    void Gear(glm::vec3 pos, bool countTotal = true) {
        static int count = 0;
        Entity g = m_world.CreateEntity("Gear");
        g.Local().position = pos;
        g.Add<GearComponent>(GearComponent{pos, float(++count) * 1.3f});
        // Placeholder cog: two crossed plates and a hub.
        Box("Tooth", {0, 0, 0}, {0.5f, 0.12f, 0.08f}, m_brassGlow, false, g);
        Box("Tooth", {0, 0, 0}, {0.12f, 0.5f, 0.08f}, m_brassGlow, false, g);
        Entity diag = Box("Tooth", {0, 0, 0}, {0.5f, 0.12f, 0.08f}, m_brassGlow, false, g);
        diag.Local().rotation = Roll(45.0f);
        Entity diag2 = Box("Tooth", {0, 0, 0}, {0.5f, 0.12f, 0.08f}, m_brassGlow, false, g);
        diag2.Local().rotation = Roll(-45.0f);
        Ball("Hub", {0, 0, 0}, glm::vec3(0.32f, 0.32f, 0.14f), m_brassGlow, g);
        if (countTotal) ++m_gearTotal;
    }

    void Tree(glm::vec3 base, float h) {
        Box("Trunk", base + glm::vec3(0, h * 0.4f, 0), {0.35f, h * 0.8f, 0.35f}, m_bark, false);
        Ball("Canopy", base + glm::vec3(0, h * 0.85f, 0), glm::vec3(h * 0.65f, h * 0.55f, h * 0.65f), m_leaves);
        Ball("Canopy", base + glm::vec3(h * 0.25f, h * 0.7f, 0.2f), glm::vec3(h * 0.45f), m_leaves);
    }

    void House(glm::vec3 base, float w, float h, const MaterialRef& walls) {
        Box("House", base + glm::vec3(0, h * 0.5f, 0), {w, h, 3.0f}, walls, false);
        Entity roof = Box("Roof", base + glm::vec3(0, h, 0), {w * 0.74f, w * 0.74f, 2.96f}, m_roof, false); // a prism: lower half hides in the walls
        roof.Local().rotation = Roll(45.0f);
        Box("Door", base + glm::vec3(0, 0.75f, 1.52f), {0.8f, 1.5f, 0.06f}, m_wood, false);
        Box("Window", base + glm::vec3(-w * 0.28f, h * 0.6f, 1.52f), {0.6f, 0.6f, 0.05f}, m_windowGlow, false);
        Box("Chimney", base + glm::vec3(w * 0.22f, h + w * 0.2f, 0), {0.4f, 1.0f, 0.4f}, m_stone, false);
    }

    void Lamp(glm::vec3 base, bool lit) { // a lamp post (checkpoints light theirs)
        Box("LampPost", base + glm::vec3(0, 1.1f, 0), {0.12f, 2.2f, 0.12f}, m_iron, false);
        Entity head = Ball("LampHead", base + glm::vec3(0, 2.3f, 0), glm::vec3(0.32f), lit ? m_lampOn : m_lampOff);
        head.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.75f, 0.4f}, lit ? 5.0f : 0.0f, 7.0f, 0.15f});
    }

    void Checkpoint(float x, float y, int index) {
        Entity c = m_world.CreateEntity("Checkpoint");
        c.Local().position = {x, y, -0.9f};
        c.Add<CheckpointComponent>(CheckpointComponent{index, index == 0});
        Box("CheckPost", {0, 1.1f, 0}, {0.14f, 2.2f, 0.14f}, m_iron, false, c);
        Entity head = Ball("CheckLamp", {0, 2.35f, 0}, glm::vec3(0.38f), index == 0 ? m_lampOn : m_lampOff, c);
        head.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.7f, 0.35f}, index == 0 ? 6.0f : 0.0f, 8.0f, 0.1f});
    }

    void Crate(float x, float groundY, int gears) {
        Entity c = Box("Crate", {x, groundY + 0.4f, 0.0f}, glm::vec3(0.8f), m_crate);
        c.Add<CrateComponent>(CrateComponent{gears});
        for (float yy : {-0.42f, 0.42f}) Box("CrateBand", {0, yy, 0.0f}, {1.04f, 0.1f, 1.04f}, m_iron, false, c);
        Entity brace = Box("CrateBrace", {0, 0, 0.51f}, {1.25f, 0.1f, 0.02f}, m_wood, false, c);
        brace.Local().rotation = Roll(45.0f);
        m_gearTotal += gears; // the gears inside count toward the total
    }

    void Banana(glm::vec3 at) {
        static int n = 0;
        Entity b = m_world.CreateEntity("Banana");
        b.Local().position = at;
        b.Add<BananaComponent>(BananaComponent{at, float(++n)});
        auto yellow = Mat("Banana", {1.0f, 0.85f, 0.2f, 1.0f}, 0.5f, 0.0f, glm::vec3(0.35f, 0.28f, 0.0f));
        Entity a = Ball("Peel", {-0.1f, 0.05f, 0}, glm::vec3(0.36f, 0.13f, 0.13f), yellow, b);
        a.Local().rotation = Roll(30.0f);
        Entity c = Ball("Peel", {0.12f, 0.05f, 0}, glm::vec3(0.36f, 0.13f, 0.13f), yellow, b);
        c.Local().rotation = Roll(-30.0f);
        Ball("Stem", {0.0f, -0.04f, 0}, glm::vec3(0.07f), Mat("Stem", {0.35f, 0.25f, 0.1f, 1.0f}, 0.8f), b);
    }

    void Vent(float x, float groundY, float period, float offset) {
        Entity v = m_world.CreateEntity("Vent");
        v.Local().position = {x, groundY, 0.0f};
        v.Add<VentComponent>(VentComponent{period, offset, 1.2f, false});
        Box("Grate", {0, 0.03f, 0}, {0.9f, 0.08f, 0.9f}, m_iron, false, v);
        for (float gx : {-0.25f, 0.0f, 0.25f}) Box("Slot", {gx, 0.08f, 0}, {0.08f, 0.04f, 0.8f}, m_rust, false, v);
        Box("Pipe", {0, -0.3f, -0.9f}, {0.3f, 0.6f, 0.3f}, m_rust, false, v);
        Entity jet = m_world.CreateEntity("Steam", v);
        jet.Local().position = {0, 0.1f, 0};
        auto& fx = jet.Add<ParticleEmitterComponent>(ParticlePreset("Smoke"));
        fx.colorStart = {0.95f, 0.95f, 1.0f, 0.8f};
        fx.colorEnd = {1.0f, 1.0f, 1.0f, 0.0f};
        fx.sizeStart = 0.35f;
        fx.spread = 0.18f;
        fx.emitting = false;
    }

    Entity Drone(float minX, float maxX, float y) {
        Entity e = m_world.CreateEntity("Drone");
        e.Local().position = {(minX + maxX) * 0.5f, y, 0.0f};
        EnemyComponent ec;
        ec.kind = EnemyComponent::Kind::Drone;
        ec.minX = minX, ec.maxX = maxX, ec.y = y, ec.speed = 1.0f, ec.hp = 1, ec.damage = 1, ec.size = 1.0f;
        ec.fireTimer = 1.5f + std::fmod(minX, 1.0f);
        e.Add<EnemyComponent>(ec);
        // Placeholder: an iron ball with a brass ring, a blue eye and a spinning rotor.
        Ball("Body", {0, 0, 0}, glm::vec3(0.55f), m_iron, e);
        Ball("Ring", {0, 0, 0}, glm::vec3(0.7f, 0.12f, 0.7f), m_brass, e);
        Ball("Eye", {0.24f, 0.02f, 0}, glm::vec3(0.2f), m_boltMat, e);
        Entity rotor = m_world.CreateEntity("Rotor", e);
        rotor.Local().position = {0, 0.4f, 0};
        Box("Blade", {0, 0, 0}, {0.9f, 0.04f, 0.12f}, m_iron, false, rotor);
        Box("Blade", {0, 0, 0}, {0.12f, 0.04f, 0.9f}, m_iron, false, rotor);
        Box("Mast", {0, 0.32f, 0}, {0.06f, 0.16f, 0.06f}, m_iron, false, e);
        return e;
    }

    Entity Crawler(float minX, float maxX, float y) {
        Entity e = m_world.CreateEntity("Crawler");
        e.Local().position = {(minX + maxX) * 0.5f, y, 0.0f};
        EnemyComponent ec;
        ec.kind = EnemyComponent::Kind::Crawler;
        ec.minX = minX, ec.maxX = maxX, ec.y = y, ec.speed = 1.6f, ec.hp = 2, ec.damage = 1, ec.size = 1.35f;
        e.Add<EnemyComponent>(ec);
        // Placeholder: a rusty box beetle with a red eye and stubby legs.
        Entity body = Box("Body", {0, 0.38f, 0}, {0.95f, 0.5f, 0.75f}, m_rust, false, e);
        Box("Shell", {0, 0.62f, 0}, {0.75f, 0.12f, 0.6f}, m_iron, false, e);
        Ball("Eye", {0.5f, 0.42f, 0.0f}, glm::vec3(0.2f), m_redGlow, e);
        for (float lx : {-0.32f, 0.0f, 0.32f})
            for (float lz : {-0.4f, 0.4f}) Box("Leg", {lx, 0.1f, lz}, {0.1f, 0.22f, 0.1f}, m_iron, false, e);
        (void)body;
        return e;
    }

    Entity Brute(float minX, float maxX, float y) {
        Entity e = m_world.CreateEntity("Brute");
        e.Local().position = {(minX + maxX) * 0.5f, y, 0.0f};
        EnemyComponent ec;
        ec.kind = EnemyComponent::Kind::Brute;
        ec.minX = minX, ec.maxX = maxX, ec.y = y, ec.speed = 1.2f, ec.hp = 5, ec.damage = 2;
        e.Add<EnemyComponent>(ec);
        // Placeholder: a hulking boiler on legs with a furnace eye.
        Box("Body", {0, 1.2f, 0}, {1.5f, 1.5f, 1.2f}, m_rust, false, e);
        Box("Belly", {0.0f, 1.0f, 0.0f}, {1.6f, 0.35f, 1.3f}, m_iron, false, e);
        Box("Stack", {-0.4f, 2.25f, 0}, {0.3f, 0.6f, 0.3f}, m_iron, false, e);
        Ball("Eye", {0.78f, 1.45f, 0.0f}, glm::vec3(0.32f), m_redGlow, e);
        Box("Arm", {0.55f, 0.9f, 0.7f}, {0.9f, 0.3f, 0.3f}, m_iron, false, e);
        Box("Arm", {0.55f, 0.9f, -0.7f}, {0.9f, 0.3f, 0.3f}, m_iron, false, e);
        Box("Leg", {-0.4f, 0.25f, 0.35f}, {0.35f, 0.5f, 0.35f}, m_iron, false, e);
        Box("Leg", {0.4f, 0.25f, -0.35f}, {0.35f, 0.5f, 0.35f}, m_iron, false, e);
        Entity smoke = m_world.CreateEntity("Smoke", e);
        smoke.Local().position = {-0.4f, 2.6f, 0.0f};
        auto& fx = smoke.Add<ParticleEmitterComponent>(ParticlePreset("Smoke"));
        fx.rate = 8.0f;
        fx.sizeStart = 0.15f;
        return e;
    }

    Entity SpawnNpc(int id, const char* model, float x, float height, float yaw) {
        Entity root = m_world.CreateEntity(m_npcs[id].name);
        root.Local().position = {x, 0.0f, -0.6f};
        root.Add<NpcComponent>(NpcComponent{id, yaw});
        if (auto m = Assets::LoadModel(model)) {
            Entity body = m_world.Instantiate(*m, "Body", root);
            body.Local().scale = glm::vec3(height);
            body.Local().rotation = Yaw(yaw);
        } else {
            Box("Placeholder", {0, height * 0.5f, 0}, {0.6f, height, 0.6f}, m_rust, false, root);
        }
        return root;
    }

    void SetupNpcs() {
        m_npcs = {
            {"Croak Elder", "Apothecary",
             {"Ah, young Gearpaw. Off to the Old Workshop at last?",
              "The causeway has gone wild. Rust Crawlers chew anything with a bolt in it.",
              "Here: a spoon of bog tonic. It mends what the rust breaks. (Hearts restored.)",
              "Come back whole. My knees can't fetch you from the pit again."}},
            {"Gator Smith", "Armsmith",
             {"That arm of yours still ticking? Let me look... good pistons, good spring.",
              "Two tricks to remember. Tap J or left click up to three times: jab, swing, then the Boiler Breaker.",
              "Punch in the air for a quick jab. Hold down and punch in the air to slam down with a Ground Pound.",
              "Spark Drones spit bolts. Face them with your shield up and the bolt flies straight back at 'em.",
              "Hold K or right click and the arm locks into a shield. You walk slow, but nothing gets through the front.",
              "There's a Rust Brute by the workshop. Let it charge into your shield, then punch it while it's dazed."}},
            {"Elemental Elf", "Keeper of Ice and Coal",
             {"The ice remembers the workshop as it was. The coal remembers how it burned.",
              "Gather the brass gears along the way. Whoever built that door wanted them back.",
              "Lamps along the road will keep your place if you fall. Touch one to light it.",
              "The old wall in the Yard is too tall to jump. Leap at it and your arm will catch the edge - then climb."}},
        };
    }

    void BuildLevel() {
        m_world.Clear();
        m_groundTops.clear();
        m_gearTotal = 0;
        m_cube = std::shared_ptr<Mesh>(Mesh::Cube());
        m_ball = std::shared_ptr<Mesh>(Mesh::Sphere(0.5f, 24, 12));
        m_grass = Mat("Grass", {0.36f, 0.58f, 0.26f, 1.0f}, 0.9f);
        m_earth = Mat("Earth", {0.42f, 0.3f, 0.2f, 1.0f}, 0.95f);
        m_stone = Mat("Stone", {0.55f, 0.53f, 0.5f, 1.0f}, 0.85f);
        m_mossStone = Mat("MossStone", {0.4f, 0.52f, 0.33f, 1.0f}, 0.9f);
        m_wood = Mat("Wood", {0.55f, 0.36f, 0.2f, 1.0f}, 0.8f);
        m_bark = Mat("Bark", {0.38f, 0.26f, 0.16f, 1.0f}, 0.9f);
        m_leaves = Mat("Leaves", {0.3f, 0.55f, 0.25f, 1.0f}, 0.85f);
        m_roof = Mat("Roof", {0.62f, 0.27f, 0.18f, 1.0f}, 0.75f);
        m_plaster = Mat("Plaster", {0.86f, 0.8f, 0.68f, 1.0f}, 0.9f);
        m_plasterBlue = Mat("PlasterBlue", {0.6f, 0.7f, 0.78f, 1.0f}, 0.9f);
        m_iron = Mat("Iron", {0.18f, 0.17f, 0.17f, 1.0f}, 0.45f, 0.8f);
        m_rust = Mat("Rust", {0.55f, 0.27f, 0.13f, 1.0f}, 0.7f, 0.4f);
        m_brass = Mat("Brass", {0.85f, 0.62f, 0.25f, 1.0f}, 0.3f, 1.0f);
        m_brassGlow = Mat("BrassGlow", {0.9f, 0.68f, 0.28f, 1.0f}, 0.3f, 1.0f, glm::vec3(0.6f, 0.4f, 0.1f));
        m_redGlow = Mat("RedGlow", {0.2f, 0.02f, 0.02f, 1.0f}, 0.4f, 0.0f, glm::vec3(4.0f, 0.4f, 0.2f));
        m_windowGlow = Mat("WindowGlow", {0.3f, 0.25f, 0.1f, 1.0f}, 0.5f, 0.0f, glm::vec3(1.6f, 1.1f, 0.4f));
        m_lampOn = Mat("LampOn", {1.0f, 0.85f, 0.5f, 1.0f}, 0.4f, 0.0f, glm::vec3(4.0f, 2.8f, 1.2f));
        m_lampOff = Mat("LampOff", {0.3f, 0.3f, 0.32f, 1.0f}, 0.4f, 0.3f);
        m_shieldMat = Mat("ShieldGlow", {0.85f, 0.65f, 0.3f, 1.0f}, 0.25f, 1.0f, glm::vec3(0.3f, 0.6f, 1.2f));
        m_crate = Mat("Crate", {0.62f, 0.44f, 0.24f, 1.0f}, 0.85f);
        m_boltMat = Mat("Bolt", {0.2f, 0.55f, 1.0f, 1.0f}, 0.3f, 0.0f, glm::vec3(0.35f, 1.3f, 3.2f));
        m_hill = Mat("Hill", {0.33f, 0.47f, 0.3f, 1.0f}, 1.0f);
        m_farHill = Mat("FarHill", {0.45f, 0.55f, 0.55f, 1.0f}, 1.0f);
        SetupNpcs();

        // Late afternoon: warm sun from the front-left, soft sky, a little haze for depth.
        Environment& env = m_world.environment;
        env = {};
        env.skyZenith = {0.16f, 0.36f, 0.75f};
        env.skyHorizon = {0.7f, 0.68f, 0.62f};
        env.groundColor = {0.16f, 0.14f, 0.1f};
        env.ambientIntensity = 0.55f;
        env.fogDensity = 0.0025f;
        env.exposure = 0.85f;
        env.shadowDistance = 45.0f;
        Entity sun = m_world.CreateEntity("Sun");
        sun.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(0.45f, -0.7f, -0.55f)), glm::vec3(0, 1, 0));
        sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, {1.0f, 0.9f, 0.75f}, 2.6f});

        // --- Play-plane geometry -------------------------------------------------------------
        Ground(-16.0f, 26.0f, 0.0f);       // Mossy Hollow
        Ground(29.0f, 36.0f, 0.0f);        // first hop
        Pillar(39.0f, 0.6f);               // stepping pillars over the pit
        Pillar(43.0f, 1.2f);
        Ground(46.0f, 60.0f, 0.0f);        // Crawler run
        { // moving platform over the wide pit: its ends meet each ledge, so you can step on and off
            Entity p = m_world.CreateEntity("Platform");
            p.Local().position = {61.35f, -0.2f, 0.0f};
            p.Local().scale = {2.6f, 0.4f, 2.0f};
            p.Add<MeshRendererComponent>(m_cube, m_wood);
            p.Add<RigidBodyComponent>(RigidBodyComponent::Kinematic(Collider::Box(glm::vec3(0.5f))));
            p.Add<MovingPlatform>(MovingPlatform{61.35f, 70.65f, 7.0f});
            Box("Rail", {0, 0.75f, -0.45f}, {1.0f, 0.12f, 0.06f}, m_iron, false, p);
        }
        Ground(72.0f, 90.0f, 0.0f);        // the Yard gate area
        Ledge(77.0f, 2.0f, 3.0f);          // optional ledges (gears up there)
        Ledge(81.5f, 3.4f, 2.6f);
        Ground(90.0f, 128.0f, 1.5f);       // raised yard: Brute and the workshop
        Box("Step", {89.2f, 0.4f, 0.0f}, {1.4f, 0.8f, 2.0f}, m_stone); // a step up to it
        m_groundTops.push_back({88.5f, 89.9f, 0.8f});
        // The chasm under the pits (visual only): a dark back wall and a floor below the fall line.
        auto chasm = Mat("Chasm", {0.09f, 0.08f, 0.08f, 1.0f}, 1.0f);
        Box("ChasmWall", {56.0f, -5.0f, -4.7f}, {150.0f, 9.4f, 0.4f}, chasm, false);
        Box("ChasmFloor", {56.0f, -10.0f, -1.0f}, {150.0f, 1.0f, 8.0f}, chasm, false);
        // The old wall in the Yard: too tall to jump (2.7 m), so Gearpaw catches the top edge and climbs.
        Box("OldWall", {97.5f, 1.5f + 1.35f, 0.0f}, {2.0f, 2.7f, 2.4f}, m_stone);
        Box("OldWallCap", {97.5f, 4.15f, 0.0f}, {2.2f, 0.2f, 2.6f}, m_mossStone, false);
        m_groundTops.push_back({96.5f, 98.5f, 4.2f});
        Box("EndWall", {129.0f, 5.0f, 0.0f}, {2.0f, 12.0f, 6.0f}, m_stone);
        Box("StartWall", {-17.0f, 5.0f, 0.0f}, {2.0f, 12.0f, 6.0f}, m_stone);

        // --- Mossy Hollow: houses, trees, the three villagers ----------------------------------
        House({-9.0f, 0.0f, -4.5f}, 4.0f, 3.0f, m_plaster);
        House({4.0f, 0.0f, -5.5f}, 4.5f, 3.4f, m_plasterBlue);
        House({16.0f, 0.0f, -4.8f}, 3.6f, 2.8f, m_plaster);
        for (float x : {-13.0f, -4.0f, 9.0f, 22.0f}) Tree({x, 0.0f, -3.2f}, 3.0f + std::fmod(std::abs(x) * 0.37f, 1.2f));
        Lamp({-2.0f, 0.0f, -1.6f}, true);
        Lamp({14.0f, 0.0f, -1.6f}, true);
        // Apothecary stall
        Box("Stall", {6.0f, 0.5f, -2.0f}, {2.2f, 1.0f, 0.9f}, m_wood, false);
        for (int i = 0; i < 4; ++i)
            Ball("Bottle", {5.3f + 0.45f * float(i), 1.15f, -2.0f}, glm::vec3(0.18f, 0.3f, 0.18f),
                 Mat("Potion", {0.3f, 0.9f, 0.5f, 1.0f}, 0.2f, 0.0f, glm::vec3(0.1f, 0.6f, 0.3f) * float(1 + i % 2)));
        // Smithy: anvil and a forge glow
        Box("Anvil", {13.0f, 0.35f, -1.6f}, {0.9f, 0.7f, 0.5f}, m_iron, false);
        {
            Entity forge = m_world.CreateEntity("Forge");
            forge.Local().position = {14.6f, 0.6f, -2.4f};
            Box("ForgeBody", {0, -0.1f, 0}, {1.2f, 1.0f, 1.0f}, m_stone, false, forge);
            Entity fire = m_world.CreateEntity("ForgeFire", forge);
            fire.Local().position = {0, 0.45f, 0};
            fire.Add<ParticleEmitterComponent>(ParticlePreset("Fire")).sizeStart = 0.22f;
            fire.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.5f, 0.2f}, 6.0f, 5.0f, 0.4f});
        }
        // The Elemental Elf's shrine: coal fire on one side, ice motes on the other
        Box("Shrine", {20.0f, 0.3f, -2.2f}, {1.6f, 0.6f, 1.0f}, m_stone, false);
        {
            Entity coal = m_world.CreateEntity("CoalFire");
            coal.Local().position = {19.4f, 0.7f, -2.2f};
            coal.Add<ParticleEmitterComponent>(ParticlePreset("Fire")).sizeStart = 0.15f;
            Entity ice = m_world.CreateEntity("IceMotes");
            ice.Local().position = {20.6f, 0.9f, -2.2f};
            auto& fx = ice.Add<ParticleEmitterComponent>(ParticlePreset("Magic"));
            fx.colorStart = {0.5f, 0.85f, 1.0f, 1.0f};
            fx.colorEnd = {0.2f, 0.4f, 1.0f, 0.0f};
            fx.rate = 25.0f;
            ice.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {0.5f, 0.75f, 1.0f}, 3.0f, 4.0f, 0.0f});
        }
        SpawnNpc(0, "assets/models/CroakElder.glb", 7.5f, 1.35f, 0.0f);
        SpawnNpc(1, "assets/models/GatorSmith.glb", 12.0f, 1.75f, 0.0f);
        SpawnNpc(2, "assets/models/ElementalElf.glb", 18.6f, 1.6f, 0.0f);
        // A signpost at the village edge
        Box("SignPost", {25.0f, 0.7f, -1.4f}, {0.15f, 1.4f, 0.15f}, m_wood, false);
        Box("Sign", {25.0f, 1.3f, -1.4f}, {1.3f, 0.45f, 0.08f}, m_wood, false);

        // --- Scenery along the causeway (background only) -------------------------------------
        for (float x = 30.0f; x < 125.0f; x += 7.5f) {
            const float h = 2.6f + std::fmod(x * 0.731f, 1.6f);
            const float top = x > 90.0f ? 1.5f : 0.0f;
            if ((x > 36 && x < 46) || (x > 60 && x < 72)) continue; // pits
            Tree({x + 1.3f, top, -3.4f}, h);
        }
        Box("Ruin", {101.0f, 3.5f, -4.0f}, {1.2f, 4.0f, 1.2f}, m_stone, false);
        Box("Ruin", {107.0f, 3.0f, -4.5f}, {1.2f, 3.0f, 1.2f}, m_stone, false);
        // The Old Workshop and its door (the goal)
        Box("Workshop", {123.0f, 5.0f, -4.0f}, {9.0f, 7.0f, 4.0f}, m_stone, false);
        Box("WorkshopRoof", {123.0f, 8.8f, -4.0f}, {10.0f, 0.6f, 4.6f}, m_iron, false);
        Box("Door", {kGoalX, 2.9f, -1.98f}, {2.2f, 2.8f, 0.1f}, m_brass, false);
        Ball("DoorGear", {kGoalX, 4.8f, -1.9f}, glm::vec3(1.2f, 1.2f, 0.25f), m_brassGlow);
        {
            Entity glow = m_world.CreateEntity("DoorLight");
            glow.Local().position = {kGoalX, 3.0f, -0.8f};
            glow.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.8f, 0.4f}, 6.0f, 6.0f, 0.0f});
        }
        // Distant hills
        for (int i = 0; i < 14; ++i) {
            const float x = -30.0f + float(i) * 13.0f;
            const float r = 14.0f + std::fmod(float(i) * 7.3f, 9.0f);
            Ball("Hill", {x, -r * 0.35f, -30.0f - std::fmod(float(i) * 5.1f, 8.0f)}, glm::vec3(r * 1.6f, r, r), i % 2 ? m_farHill : m_hill);
        }

        // Clouds and birds drifting across the sky, fireflies in the village
        auto cloudMat = Mat("Cloud", {1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 0.0f, glm::vec3(0.35f, 0.35f, 0.38f));
        for (int i = 0; i < 9; ++i) {
            Entity c = m_world.CreateEntity("Cloud");
            c.Local().position = {-30.0f + float(i) * 19.0f, 11.0f + std::fmod(float(i) * 3.7f, 4.0f), -22.0f - std::fmod(float(i) * 4.1f, 6.0f)};
            c.Add<CloudComponent>(CloudComponent{0.25f + 0.1f * float(i % 3)});
            for (int k = 0; k < 4; ++k)
                Ball("Puff", {float(k) * 1.6f - 2.4f, (k % 2) * 0.6f, 0}, glm::vec3(3.0f - float(k % 3) * 0.5f, 1.6f, 1.6f), cloudMat, c);
        }
        auto birdMat = Mat("Bird", {0.12f, 0.1f, 0.1f, 1.0f}, 0.9f);
        for (int i = 0; i < 3; ++i) {
            Entity b = m_world.CreateEntity("Bird");
            b.Local().position = {-20.0f + float(i) * 45.0f, 8.5f + float(i), -14.0f};
            b.Add<BirdComponent>(BirdComponent{2.5f + float(i) * 0.6f, float(i) * 2.1f});
            Box("Wing", {0.22f, 0, 0}, {0.45f, 0.04f, 0.12f}, birdMat, false, b);
            Box("Wing", {-0.22f, 0, 0}, {0.45f, 0.04f, 0.12f}, birdMat, false, b);
        }
        for (glm::vec3 at : {glm::vec3{-6.0f, 1.2f, -2.5f}, glm::vec3{9.5f, 1.5f, -2.5f}, glm::vec3{22.5f, 1.2f, -2.2f}}) {
            Entity f = m_world.CreateEntity("Fireflies");
            f.Local().position = at;
            auto& fx = f.Add<ParticleEmitterComponent>(ParticlePreset("Magic"));
            fx.colorStart = {0.85f, 1.0f, 0.4f, 1.0f};
            fx.colorEnd = {0.6f, 0.9f, 0.2f, 0.0f};
            fx.rate = 4.0f;
            fx.sizeStart = 0.07f;
        }

        // --- Checkpoints, gears, enemies ---------------------------------------------------------
        Checkpoint(0.0f, 0.0f, 0);
        Checkpoint(47.5f, 0.0f, 1);
        Checkpoint(73.5f, 0.0f, 2);
        Checkpoint(92.0f, 1.5f, 3);

        for (float x : {3.0f, 10.0f, 16.0f, 23.0f}) Gear({x, 1.0f, 0.0f});           // village (easy)
        for (float x : {27.5f, 31.0f, 34.0f}) Gear({x, x < 28 ? 2.0f : 1.0f, 0.0f}); // first hop
        Gear({39.0f, 2.4f, 0.0f});
        Gear({43.0f, 3.0f, 0.0f});
        for (float x : {50.0f, 53.0f, 56.0f, 59.0f}) Gear({x, 1.0f, 0.0f});
        Gear({66.0f, 2.0f, 0.0f}); // over the moving platform
        for (float x : {75.0f, 85.0f, 88.0f}) Gear({x, 1.0f, 0.0f});
        for (float x : {76.0f, 78.0f}) Gear({x, 3.0f, 0.0f}); // ledge 1
        for (float x : {81.0f, 82.0f}) Gear({x, 4.4f, 0.0f}); // ledge 2
        for (float x : {94.0f, 101.0f, 105.0f, 110.0f, 115.0f, 119.0f}) Gear({x, 2.5f, 0.0f});
        Gear({97.5f, 5.0f, 0.0f}); // on top of the old wall

        // Breakable crates (punch them; gears inside)
        Crate(31.5f, 0.0f, 2);
        Crate(54.5f, 0.0f, 2);
        Crate(80.0f, 0.0f, 3);
        Crate(93.5f, 1.5f, 2);
        Crate(113.0f, 1.5f, 3);
        // Bananas: +1 heart when you're hurt
        Banana({43.0f, 2.2f, 0.0f});
        Banana({74.5f, 1.0f, 0.0f});
        Banana({95.0f, 2.4f, 0.0f});
        Banana({108.0f, 2.3f, 0.0f});
        // Steam vents
        Vent(51.5f, 0.0f, 3.6f, 0.0f);
        Vent(57.0f, 0.0f, 3.6f, 1.8f);
        Vent(85.5f, 0.0f, 4.0f, 0.6f);
        Vent(102.5f, 1.5f, 4.4f, 2.0f);
        // Spark Drones (hover, shoot bolts; reflect them with the shield or jump and punch)
        Drone(30.0f, 35.0f, 1.8f);
        Drone(63.0f, 69.0f, 2.0f);
        Drone(83.0f, 89.0f, 1.8f);
        Drone(117.0f, 121.0f, 3.3f);

        Crawler(49.0f, 58.0f, 0.0f);
        Crawler(75.0f, 80.0f, 0.0f);
        Crawler(83.0f, 88.5f, 0.0f);
        Brute(104.0f, 116.0f, 1.5f);

        SpawnHero();

        m_titleCam = m_world.CreateEntity("TitleCamera");
        m_titleCam.Add<CameraComponent>().primary = false;
        m_world.RefreshTransforms();
    }

    void SpawnHero() {
        m_player = m_world.CreateEntity("Player");
        m_player.Local().position = {m_startX, 0.05f + GroundTopAt(m_startX), 0.0f};
        auto& cc = m_player.Add<CharacterControllerComponent>();
        cc.height = 0.95f; // a kid-sized capsule
        cc.radius = 0.25f;
        cc.jumpSpeed = kJumpSpeed;
        cc.stepHeight = 0.3f;

        // The visual hangs off a pivot so it can turn, lean and squash without touching physics.
        m_heroPivot = m_world.CreateEntity("HeroPivot", m_player);
        if (auto model = Assets::LoadModel("assets/models/Gearpaw.glb")) {
            m_hero = m_world.Instantiate(*model, "GearpawModel", m_heroPivot);
            m_animated = m_hero.Has<AnimatorComponent>();
            m_heroScale = kHeroHeight / (m_animated ? kRiggedHeight : 1.0f);
            m_hero.Local().scale = glm::vec3(m_heroScale);
            if (m_animated) {
                auto& anim = m_hero.Get<AnimatorComponent>();
                anim.inPlace = true; // the game moves Gearpaw; clips that travel are pinned in place
                std::string names;
                for (const auto& c : anim.clips) names += c->name + " ";
                EMBER_INFO("Gearpaw clips: {}", names);
            }
        } else {
            m_hero = Box("HeroPlaceholder", {0, kHeroHeight * 0.5f, 0}, {0.6f, kHeroHeight, 0.5f}, m_brass, false, m_heroPivot);
        }
        // Mechanical-arm effects (placeholders): a piston fist for the punch and a brass shield.
        m_fist = m_world.CreateEntity("PistonFist", m_heroPivot);
        Ball("FistHead", {0, 0, 0}, glm::vec3(0.42f), m_brassGlow, m_fist);
        Box("FistRod", {-0.3f, 0, 0}, {0.6f, 0.1f, 0.1f}, m_iron, false, m_fist);
        m_fist.Local().scale = glm::vec3(0.0f);
        m_shield = m_world.CreateEntity("GearShield", m_player);
        Ball("ShieldDisc", {0, 0, 0}, glm::vec3(0.14f, 0.85f, 0.85f), m_shieldMat, m_shield);
        Ball("ShieldHub", {0.05f, 0, 0}, glm::vec3(0.1f, 0.26f, 0.26f), m_brass, m_shield);
        m_shield.Local().scale = glm::vec3(0.0f);

        m_sparks = m_world.CreateEntity("PunchSparks");
        auto& fx = m_sparks.Add<ParticleEmitterComponent>(ParticlePreset("Sparks"));
        fx.emitting = false;
        m_dust = m_world.CreateEntity("FootDust", m_player);
        m_dust.Add<ParticleEmitterComponent>(ParticlePreset("Dust")).emitting = false;

        m_camera = m_world.CreateEntity("Camera");
        auto& cam = m_camera.Add<CameraComponent>();
        cam.fovDegrees = 40.0f;
        cam.primary = false;
        m_camPos = m_player.Local().position;
        m_checkpoint = m_player.Local().position;
    }

    // Height of the ground at x (the highest strip there), or a very low number over a pit.
    float GroundTopAt(float x) const {
        float best = -100.0f;
        for (const auto& g : m_groundTops)
            if (x >= g.x0 && x <= g.x1) best = std::max(best, g.top);
        return best < -99.0f ? 0.0f : best;
    }

    // ======================================================================================
    // States
    // ======================================================================================
    void SetState(State s) {
        m_state = s;
        Input::SetRelativeMouse(false);
        const bool title = s == State::Title;
        if (m_titleCam.Valid()) m_titleCam.Get<CameraComponent>().primary = title;
        if (m_camera.Valid()) m_camera.Get<CameraComponent>().primary = !title;
        if (s != State::Playing && m_player.Valid()) {
            auto& cc = m_player.Get<CharacterControllerComponent>();
            cc.moveVelocity = glm::vec3(0.0f);
            m_vx = 0.0f;
        }
    }

    void EnterTitle() {
        if (m_state != State::Title) BuildLevel();
        m_titleX = -8.0f;
        SetState(State::Title);
    }

    void StartGame() {
        m_hearts = kMaxHearts;
        m_gears = 0;
        m_scrapped = 0;
        m_falls = 0;
        m_elapsed = 0.0f;
        m_invuln = 0.0f;
        m_endTimer = -1.0f;
        m_talked = {false, false, false};
        m_tonicGiven = false;
        Message("Head right to the Old Workshop.  Talk to the villagers with E.", 5.0f);
        SetState(State::Playing);
    }

    void Restart() {
        BuildLevel();
        StartGame();
    }

    void Message(std::string text, float seconds = 2.5f) {
        m_message = std::move(text);
        m_messageTimer = seconds;
    }

    void UpdateTitle(float dt) {
        m_titleX += dt * 1.4f;
        if (m_titleX > 26.0f) m_titleX = -8.0f;
        const glm::vec3 eye{m_titleX, 3.2f, 12.5f};
        m_titleCam.Local().position = eye;
        m_titleCam.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(m_titleX + 2.0f, 1.4f, -1.0f) - eye), glm::vec3(0, 1, 0));
        m_titleCam.Get<CameraComponent>().fovDegrees = 45.0f;
        if (Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasKeyPressed(SDL_SCANCODE_SPACE) ||
            Input::WasMousePressed(MouseButton::Left))
            StartGame();
    }

    // ======================================================================================
    // The hero: movement, jumping, the mechanical arm
    // ======================================================================================
    struct Controls {
        float move = 0.0f;
        bool jumpPressed = false, punchPressed = false, shieldHeld = false, talkPressed = false, downHeld = false;
    };

    Controls ReadControls() {
        Controls c;
        if (m_playtest) return m_botControls;
        const bool mouseFree = !ImGui::GetIO().WantCaptureMouse;
        if (Input::IsKeyDown(SDL_SCANCODE_A) || Input::IsKeyDown(SDL_SCANCODE_LEFT)) c.move -= 1.0f;
        if (Input::IsKeyDown(SDL_SCANCODE_D) || Input::IsKeyDown(SDL_SCANCODE_RIGHT)) c.move += 1.0f;
        c.jumpPressed = Input::WasKeyPressed(SDL_SCANCODE_SPACE) || Input::WasKeyPressed(SDL_SCANCODE_W) ||
                        Input::WasKeyPressed(SDL_SCANCODE_UP);
        c.punchPressed = Input::WasKeyPressed(SDL_SCANCODE_J) || (mouseFree && Input::WasMousePressed(MouseButton::Left));
        c.shieldHeld = Input::IsKeyDown(SDL_SCANCODE_K) || (mouseFree && Input::IsMouseDown(MouseButton::Right));
        c.talkPressed = Input::WasKeyPressed(SDL_SCANCODE_E);
        c.downHeld = Input::IsKeyDown(SDL_SCANCODE_S) || Input::IsKeyDown(SDL_SCANCODE_DOWN);
        if (m_previewPose == "punch") c.punchPressed = m_comboStep < 0 && m_comboRest <= 0.0f; // one full combo, again and again
        if (m_previewPose == "combo") c.punchPressed = true;
        if (m_previewPose == "shield") c.shieldHeld = true;
        if (m_previewPose == "jump") c.jumpPressed = true;
        if (m_previewPose == "ride") c.move = 0.0f;
        if (m_previewPose == "grab") { // run at the next ledge, jump, catch it, then hang
            static bool caught = false;
            caught = caught || m_hang != Hang::None;
            c.move = caught ? 0.0f : 1.0f;
            c.jumpPressed = !caught && m_player.Get<CharacterControllerComponent>().onGround;
        }
        if (m_previewPose == "slam") c.jumpPressed = true, c.punchPressed = m_airTime > 0.45f;
        return c;
    }

    void UpdatePlaying(float dt) {
        m_elapsed += dt;
        m_invuln = std::max(0.0f, m_invuln - dt);
        if (m_playtest) RunBot(dt);
        const Controls in = ReadControls();
        auto& cc = m_player.Get<CharacterControllerComponent>();
        const glm::vec3 pos = m_player.Local().position;

        m_regrab = std::max(0.0f, m_regrab - dt);
        if (m_hang != Hang::None || TryGrabLedge(in, cc)) {
            UpdateHang(in, dt, cc);
        } else {
        // Shield: hold to block from the front; slows you and can't punch at the same time.
        m_shielding = in.shieldHeld && !Attacking();

        // Horizontal movement with a little inertia (less control in the air).
        if (in.move != 0.0f && !m_shielding) m_facing = in.move > 0.0f ? 1.0f : -1.0f;
        const float target = in.move * (m_shielding ? kShieldSpeed : (cc.onGround ? kRunSpeed : kAirSpeed)) *
                             (Attacking() && cc.onGround ? 0.25f : 1.0f);
        const float accel = cc.onGround ? kAccelGround : kAccelAir;
        m_vx += (target - m_vx) * std::min(1.0f, accel * dt);
        cc.moveVelocity = {m_vx, 0.0f, 0.0f};

        // Jumping with coyote time and a jump buffer, so it feels forgiving.
        m_coyote = cc.onGround ? kCoyoteTime : std::max(0.0f, m_coyote - dt);
        m_jumpBuffer = in.jumpPressed ? kJumpBuffer : std::max(0.0f, m_jumpBuffer - dt);
        if (m_jumpBuffer > 0.0f && m_coyote > 0.0f && !m_shielding && !Attacking()) {
            cc.jump = true;
            m_jumpStarted = true;
            m_vx = std::clamp(m_vx, -kAirSpeed, kAirSpeed); // take-off speed sets the jump length
            m_jumpBuffer = m_coyote = 0.0f;
            m_squash = -0.18f; // stretch on take-off
            Sfx("jump", 0.5f);
        }
        if (cc.onGround && !m_wasGrounded && m_airTime > 0.25f) { // landing
            m_squash = 0.22f;
            m_dust.Get<ParticleEmitterComponent>().Burst(10);
            Sfx("land", 0.6f);
        }
        m_airTime = cc.onGround ? 0.0f : m_airTime + dt;
        m_wasGrounded = cc.onGround;

        UpdateAttacks(dt, in.punchPressed, in.downHeld, cc);
        } // not hanging

        // Talking
        m_nearNpc = NearestNpc(pos);
        if (in.talkPressed && m_nearNpc >= 0) BeginTalk(m_nearNpc);

        // Checkpoints and falling
        for (auto [e, t, cp] : m_world.View<TransformComponent, CheckpointComponent>().each()) {
            // Lit by passing it (at any height: you might jump right over the post).
            if (cp.lit || pos.x < t.local.position.x - 0.5f || pos.x > t.local.position.x + 6.0f ||
                std::abs(pos.y - t.local.position.y) > 6.0f)
                continue;
            cp.lit = true;
            m_checkpoint = glm::vec3(t.local.position.x, t.local.position.y + 0.05f, 0.0f);
            for (Entity c : Entity(e, &m_world).Children())
                if (auto* l = c.TryGet<LightComponent>()) {
                    l->intensity = 6.0f;
                    c.Get<MeshRendererComponent>().material = m_lampOn;
                }
            Message("Lamp lit: you'll return here if you fall.", 2.5f);
            Sfx("checkpoint", 0.8f);
            EMBER_INFO("Checkpoint {} lit at x={:.1f}", cp.index, t.local.position.x);
        }
        if (pos.y < kKillY) {
            ++m_falls;
            Hurt(1, 0.0f, "You fell!");
            Respawn();
        }

        // Gears
        const glm::vec3 chest = pos + glm::vec3(0, 0.5f, 0);
        for (auto [e, t, g] : m_world.View<TransformComponent, GearComponent>().each()) {
            if (glm::length(t.local.position - chest) > 0.95f) continue;
            const glm::vec3 p = t.local.position;
            m_world.DestroyEntity(Entity(e, &m_world));
            ++m_gears;
            Sfx("gear", 0.7f, 1.0f + 0.015f * float(m_gears % 12));
            Burst(p, 20, {1.0f, 0.8f, 0.3f, 1.0f});
            break; // one per frame keeps the view iteration safe
        }

        // The workshop door
        if (pos.x > kGoalX - 1.5f && m_endTimer < 0.0f) {
            m_endTimer = 0.0f;
            Message("The workshop door grinds open!", 3.0f);
            Sfx("door", 0.9f);
            EMBER_INFO("Reached the workshop door at {}", FormatTime(m_elapsed));
        }
        if (m_endTimer >= 0.0f && (m_endTimer += dt) > 1.8f) Win();
    }

    // ---------------------------------------------------------------------------------
    // Ledge grab: in the air, moving toward a ledge, hand near its top -> catch it one-handed.
    // ---------------------------------------------------------------------------------
    struct LedgeEdge {
        float x, top, dir; // dir: +1 = wall faces left (grabbed moving right), -1 = the other way
    };

    std::vector<LedgeEdge> LedgeEdges() const {
        std::vector<LedgeEdge> out;
        auto open = [&](float x, float top) { // nothing at or above this height just past the edge?
            for (const auto& g : m_groundTops)
                if (x >= g.x0 && x <= g.x1 && g.top > top - 0.3f) return false;
            return true;
        };
        for (const auto& g : m_groundTops) {
            if (g.x0 > -15.0f && open(g.x0 - 0.3f, g.top)) out.push_back({g.x0, g.top, 1.0f});
            if (g.x1 < 127.0f && open(g.x1 + 0.3f, g.top)) out.push_back({g.x1, g.top, -1.0f});
        }
        return out;
    }

    float GripHeight() const { return kHangGripModel.y * m_heroScale; }

    bool TryGrabLedge(const Controls& in, CharacterControllerComponent& cc) {
        if (cc.onGround || m_regrab > 0.0f || in.downHeld || Attacking() || cc.velocity.y > 1.5f) return false;
        const glm::vec3 pos = m_player.Local().position;
        const float grip = pos.y + GripHeight();
        for (const LedgeEdge& l : LedgeEdges()) {
            if (m_facing != l.dir) continue;
            const float gap = (l.x - pos.x) * l.dir; // distance from his centre to the wall, ahead of him
            if (gap < 0.1f || gap > 0.75f) continue;
            if (grip < l.top - 0.3f || grip > l.top + 0.45f) continue;
            m_hang = Hang::Hanging;
            m_hangLedge = l;
            m_hangTime = 0.0f;
            m_vx = 0.0f;
            cc.moveVelocity = glm::vec3(0.0f);
            m_hangStarted = true;
            Sfx("grab", 0.8f);
            EMBER_INFO("Grabbed a ledge at x={:.1f} top={:.1f}", l.x, l.top);
            return true;
        }
        return false;
    }

    glm::vec3 HangPosition() const {
        return {m_hangLedge.x - m_hangLedge.dir * kHangWallGap, m_hangLedge.top - GripHeight(), 0.0f};
    }
    glm::vec3 ClimbEndPosition() const { return {m_hangLedge.x + m_hangLedge.dir * 0.4f, m_hangLedge.top + 0.02f, 0.0f}; }

    void UpdateHang(const Controls& in, float dt, CharacterControllerComponent& cc) {
        m_hangTime += dt;
        m_shielding = false;
        m_vx = 0.0f;
        cc.moveVelocity = glm::vec3(0.0f);
        if (m_hang == Hang::Hanging && m_hangTime > 0.15f) {
            const bool away = in.move != 0.0f && (in.move > 0.0f ? 1.0f : -1.0f) == -m_hangLedge.dir;
            if (in.jumpPressed || (in.move * m_hangLedge.dir > 0.0f && m_hangTime > 0.4f)) { // climb up
                m_hang = Hang::Climbing;
                m_hangTime = 0.0f;
                m_climbStarted = true;
                Sfx("climb", 0.8f);
            } else if (in.downHeld || away) { // let go
                m_hang = Hang::None;
                m_regrab = 0.35f;
                if (away) m_facing = -m_hangLedge.dir, m_vx = m_facing * 2.0f;
            }
        } else if (m_hang == Hang::Climbing && m_hangTime >= kClimbTime) {
            m_hang = Hang::None;
            m_regrab = 0.2f;
            m_airTime = 0.0f;
        }
        m_facing = m_hang == Hang::None ? m_facing : m_hangLedge.dir;
    }

    // Called after physics each fixed step: holds Gearpaw on the ledge (or moves him up over it).
    void HoldOnLedge() {
        if (m_hang == Hang::Hanging) {
            m_world.GetPhysics().Teleport(m_player, HangPosition(), glm::quat(1, 0, 0, 0));
        } else if (m_hang == Hang::Climbing) {
            const float t = std::clamp(m_hangTime / kClimbTime, 0.0f, 1.0f);
            const glm::vec3 a = HangPosition(), b = ClimbEndPosition();
            const float up = glm::smoothstep(0.0f, 0.6f, t), over = glm::smoothstep(0.45f, 1.0f, t); // up first, then over
            m_world.GetPhysics().Teleport(m_player, {a.x + (b.x - a.x) * over, a.y + (b.y - a.y) * up, 0.0f}, glm::quat(1, 0, 0, 0));
        }
    }

    bool Attacking() const { return m_comboStep >= 0 || m_slamState != SlamState::None; }

    // Punch taps chain into a combo; a punch in the air becomes a Ground Pound.
    void UpdateAttacks(float dt, bool pressed, bool down, CharacterControllerComponent& cc) {
        m_comboRest = std::max(0.0f, m_comboRest - dt);
        m_comboWindowLeft = std::max(0.0f, m_comboWindowLeft - dt);

        // Ground Pound
        if (m_slamState == SlamState::None && pressed && down && !cc.onGround && m_airTime > 0.12f && m_comboStep < 0) {
            Sfx("punch3", 0.8f, 0.8f);
            m_slamState = SlamState::Falling;
            m_attackStarted = true;
            m_currentMove = &kSlam;
            m_vx *= 0.3f;
            return;
        }
        if (m_slamState == SlamState::Falling && cc.onGround) {
            m_slamState = SlamState::Landing;
            m_attackTime = 0.0f;
            HitAround(kSlam);
            Sfx("slam", 1.0f);
            Shake(0.8f);
            HitStop(0.08f);
            m_dust.Get<ParticleEmitterComponent>().Burst(40);
            Burst(m_player.Local().position + glm::vec3(0, 0.1f, 0), 50, {1.0f, 0.75f, 0.35f, 1.0f});
            ComboText("Ground Pound!");
        }
        if (m_slamState == SlamState::Landing && (m_attackTime += dt) > (kSlam.to - kSlam.hitAt) / kSlam.rate) {
            m_slamState = SlamState::None;
            m_comboRest = kComboRest;
        }
        if (m_slamState != SlamState::None) return;

        // Combo
        if (pressed) {
            if (m_comboStep >= 0 && m_attackTime > kCombo[m_comboStep].HitTime() - 0.15f) m_comboQueued = true;
            else if (m_comboStep < 0 && m_comboRest <= 0.0f && !m_shielding) {
                const int next = m_comboWindowLeft > 0.0f ? m_lastStep + 1 : 0;
                StartComboStep(next < kComboLength ? next : 0, cc);
            }
        }
        if (m_comboStep < 0) return;
        const AttackMove& mv = kCombo[m_comboStep];
        m_attackTime += dt;
        if (!m_stepHit && m_attackTime >= mv.HitTime()) {
            m_stepHit = true;
            HitFront(mv);
        }
        if (m_attackTime >= mv.Duration()) {
            m_lastStep = m_comboStep;
            m_comboStep = -1;
            if (m_lastStep + 1 >= kComboLength) { // finisher done
                m_comboRest = kComboRest;
                m_comboWindowLeft = 0.0f;
            } else if (m_comboQueued) {
                StartComboStep(m_lastStep + 1, cc);
            } else {
                m_comboWindowLeft = kComboWindow;
            }
            m_comboQueued = false;
        }
    }

    void StartComboStep(int step, CharacterControllerComponent& cc) {
        m_comboStep = step;
        m_attackTime = 0.0f;
        m_stepHit = false;
        m_comboQueued = false;
        m_attackStarted = true;
        m_currentMove = &kCombo[step];
        m_punchHit.clear();
        if (cc.onGround) m_vx = m_facing * kCombo[step].lunge; // step into the blow
        if (step > 0) ComboText(std::format("{}  x{}", kCombo[step].name, step + 1));
        static const char* swing[] = {"punch1", "punch2", "punch3"};
        Sfx(swing[std::min(step, 2)], 0.8f, 0.95f + 0.1f * float(rand() % 3) / 2.0f);
    }

    void ComboText(std::string text) {
        m_comboText = std::move(text);
        m_comboTextTimer = 0.9f;
    }

    // One hit in front of Gearpaw (combo moves).
    void HitFront(const AttackMove& mv) {
        const glm::vec3 pos = m_player.Local().position;
        const glm::vec3 hitCenter = pos + glm::vec3(m_facing * mv.reach, mv.height, 0.0f);
        Sparks(hitCenter, m_facing);
        for (auto [e, t, en] : m_world.View<TransformComponent, EnemyComponent>().each()) {
            const bool brute = en.kind == EnemyComponent::Kind::Brute;
            const bool drone = en.kind == EnemyComponent::Kind::Drone;
            const float halfW = brute ? 0.9f : (drone ? 0.6f : 0.7f), height = brute ? 2.0f : (drone ? 0.6f : 1.0f);
            const glm::vec3 ep = t.local.position + glm::vec3(0, drone ? -0.3f : 0.0f, 0);
            if (std::abs(hitCenter.x - ep.x) > halfW + 0.5f || hitCenter.y < ep.y - 0.5f || hitCenter.y > ep.y + height + 0.4f) continue;
            if ((ep.x - pos.x) * m_facing < -0.3f) continue; // behind him
            DamageEnemy(Entity(e, &m_world), en, mv, m_facing, hitCenter);
        }
        BreakCratesNear(hitCenter, 0.9f);
    }

    // Everything within reach on both sides (Ground Pound).
    void HitAround(const AttackMove& mv) {
        const glm::vec3 pos = m_player.Local().position;
        std::vector<entt::entity> hit;
        for (auto [e, t, en] : m_world.View<TransformComponent, EnemyComponent>().each())
            if (std::abs(t.local.position.x - pos.x) < mv.reach + (en.kind == EnemyComponent::Kind::Brute ? 0.8f : 0.4f) &&
                std::abs(t.local.position.y - pos.y) < 1.2f)
                hit.push_back(e);
        for (entt::entity e : hit) {
            Entity ent(e, &m_world);
            if (!ent.Valid()) continue;
            const float dir = ent.Local().position.x >= pos.x ? 1.0f : -1.0f;
            DamageEnemy(ent, ent.Get<EnemyComponent>(), mv, dir, ent.Local().position + glm::vec3(0, 0.5f, 0));
        }
        BreakCratesNear(pos + glm::vec3(0, 0.3f, 0), mv.reach + 0.4f);
    }

    void BreakCratesNear(glm::vec3 at, float radius) {
        std::vector<entt::entity> broken;
        for (auto [e, t, c] : m_world.View<TransformComponent, CrateComponent>().each())
            if (std::abs(t.local.position.x - at.x) < radius + 0.4f && std::abs(t.local.position.y + 0.4f - at.y) < radius + 0.5f) broken.push_back(e);
        for (entt::entity e : broken) {
            Entity crate(e, &m_world);
            const glm::vec3 p = crate.Local().position;
            const int n = crate.Get<CrateComponent>().gears;
            m_world.DestroyEntity(crate);
            for (int i = 0; i < n; ++i) Gear(p + glm::vec3(-0.35f * float(n - 1) + 0.7f * float(i), 1.1f + 0.25f * float(i % 2), 0.0f), false);
            Burst(p + glm::vec3(0, 0.4f, 0), 30, {0.75f, 0.55f, 0.3f, 1.0f});
            Sfx("crate", 0.9f);
        }
    }

    void DamageEnemy(Entity e, EnemyComponent& en, const AttackMove& mv, float dir, glm::vec3 at) {
        const bool brute = en.kind == EnemyComponent::Kind::Brute;
        const bool dazed = en.stunTimer > 0.0f;
        const int dmg = brute && dazed ? mv.damage * 2 : mv.damage; // the Brute takes double while dazed
        en.hp -= dmg;
        en.hurtTimer = 0.2f;
        en.push = dir * (brute ? (dazed ? mv.knock * 0.6f : mv.knock * 0.15f) : mv.knock);
        if (brute && !dazed && en.charge <= 0.0f && m_messageTimer <= 0.0f) Message("Too tough! Block its charge first.", 2.0f);
        Burst(at, 30, {1.0f, 0.7f, 0.3f, 1.0f});
        const bool finisher = mv.damage >= 2;
        Sfx("hit", 0.9f, finisher ? 0.8f : 1.0f);
        HitStop(finisher ? 0.09f : 0.04f);
        Shake(finisher ? 0.6f : (brute ? 0.35f : 0.2f));
        if (en.hp <= 0) {
            const glm::vec3 ep = e.Local().position;
            ++m_scrapped;
            Burst(ep + glm::vec3(0, 0.6f, 0), 80, {1.0f, 0.5f, 0.2f, 1.0f});
            const bool drone = en.kind == EnemyComponent::Kind::Drone;
            EMBER_INFO("Scrapped a {} at x={:.1f} with {}", brute ? "Rust Brute" : (drone ? "Spark Drone" : "Rust Crawler"), ep.x, mv.name);
            Sfx(drone ? "drone_down" : "scrap", 1.0f);
            if (drone && rand() % 2 == 0) Gear(ep, false); // drones sometimes drop a gear
            if (brute) Message("The Rust Brute falls apart!", 3.0f);
            m_world.DestroyEntity(e);
        }
    }

    void Sparks(glm::vec3 at, float dir) {
        m_sparks.Local().position = at + glm::vec3(0, 0, 0.2f);
        auto& fx = m_sparks.Get<ParticleEmitterComponent>();
        fx.velocity = {dir * 3.0f, 1.0f, 0.0f};
        fx.Burst(14);
    }

    void Hurt(int amount, float fromDir, const char* why) {
        if (m_invuln > 0.0f && fromDir != 0.0f) return;
        m_hearts -= amount;
        m_flash = 1.0f;
        Sfx("hurt", 0.9f);
        Shake(0.45f);
        m_invuln = kInvulnerable;
        EMBER_INFO("{} -{} heart(s), {} left (x={:.1f})", why, amount, m_hearts, m_player.Local().position.x);
        if (fromDir != 0.0f) {
            if (m_hang != Hang::None) m_hang = Hang::None, m_regrab = 0.5f; // knocked off the ledge
            m_vx = fromDir * 8.0f; // knocked back
            m_player.Get<CharacterControllerComponent>().jump = true;
        }
        if (m_hearts <= 0) {
            Message("Gearpaw broke down... patched up at the last lamp.", 3.0f);
            m_hearts = kMaxHearts;
            Respawn();
        } else {
            Message(why, 1.6f);
        }
    }

    void Respawn() {
        m_vx = 0.0f;
        m_hang = Hang::None;
        m_world.GetPhysics().Teleport(m_player, m_checkpoint + glm::vec3(0, 0.2f, 0), glm::quat(1, 0, 0, 0));
        m_camPos = m_checkpoint;
        m_invuln = kInvulnerable;
    }

    void Sfx(const char* name, float volume = 1.0f, float pitch = 1.0f) {
        if (m_playtest) return;
        Audio::Play(std::string("assets/audio/") + name + ".wav", volume, pitch);
    }
    void SfxAt(const char* name, glm::vec3 at, float volume = 1.0f) {
        if (m_playtest || !m_player.Valid() || std::abs(at.x - m_player.Local().position.x) > 16.0f) return;
        Audio::Play(std::string("assets/audio/") + name + ".wav", volume * (1.0f - std::abs(at.x - m_player.Local().position.x) / 18.0f));
    }
    void Shake(float amount) { m_shake = std::max(m_shake, amount); }
    void HitStop(float seconds) { m_hitStop = std::max(m_hitStop, seconds); }

    void Burst(glm::vec3 at, int count, glm::vec4 color) {
        Entity b = m_world.CreateEntity("Burst");
        b.Local().position = at;
        auto& fx = b.Add<ParticleEmitterComponent>(ParticlePreset("Sparks"));
        fx.emitting = false;
        fx.burstOnStart = count;
        fx.velocity = {0.0f, 2.5f, 0.0f};
        fx.spread = 0.95f;
        fx.colorStart = color;
        b.Add<TimedDestroy>(TimedDestroy{1.5f});
    }

    // ======================================================================================
    // Enemies (placeholders): Crawlers patrol; the Brute charges and must be blocked
    // ======================================================================================
    void UpdateEnemies(float dt) {
        if (!m_player.Valid()) return;
        const glm::vec3 pos = m_player.Local().position;
        const float t = float(m_world.Time());
        for (auto [e, tr, en] : m_world.View<TransformComponent, EnemyComponent>().each()) {
            glm::vec3& p = tr.local.position;
            en.hurtTimer = std::max(0.0f, en.hurtTimer - dt);
            if (en.kind == EnemyComponent::Kind::Drone) {
                UpdateDrone(Entity(e, &m_world), tr, en, dt, t, pos);
                continue;
            }
            const bool brute = en.kind == EnemyComponent::Kind::Brute;
            float vx = en.dir * en.speed;

            if (brute) {
                en.cooldown = std::max(0.0f, en.cooldown - dt);
                const float dx = pos.x - p.x;
                const bool sees = std::abs(dx) < 7.0f && std::abs(pos.y - p.y) < 1.5f;
                if (en.stunTimer > 0.0f) {
                    en.stunTimer -= dt;
                    vx = 0.0f;
                } else if (en.charge > 0.0f) {
                    en.charge -= dt;
                    vx = en.dir * 7.5f;
                    if (p.x <= en.minX - 3.0f || p.x >= en.maxX + 3.0f) en.charge = 0.0f, en.cooldown = 1.5f;
                } else if (en.windup > 0.0f) {
                    en.windup -= dt;
                    vx = 0.0f;
                    if (en.windup <= 0.0f) en.charge = 1.2f;
                } else if (sees && en.cooldown <= 0.0f) {
                    en.dir = dx > 0.0f ? 1.0f : -1.0f;
                    en.windup = 0.7f; // stamps and glows before it charges
                    vx = 0.0f;
                }
            }
            if (!brute || (en.charge <= 0.0f && en.windup <= 0.0f && en.stunTimer <= 0.0f)) {
                if (p.x < en.minX) en.dir = 1.0f;
                if (p.x > en.maxX) en.dir = -1.0f;
            }
            p.x += (vx + en.push) * dt;
            en.push *= std::max(0.0f, 1.0f - dt * 6.0f);
            const float hop = en.windup > 0.0f ? std::abs(std::sin(t * 18.0f)) * 0.12f : 0.0f;
            const float walk = brute ? std::abs(std::sin(t * 4.0f)) * 0.05f : std::abs(std::sin(t * 10.0f + p.x)) * 0.04f;
            p.y = en.y + hop + (vx != 0.0f ? walk : 0.0f);
            const float face = (en.charge > 0.0f || en.windup > 0.0f) ? en.dir : (vx != 0.0f ? (vx > 0 ? 1.0f : -1.0f) : en.dir);
            tr.local.rotation = Yaw(face > 0 ? 0.0f : 180.0f) * Roll(en.stunTimer > 0.0f ? 12.0f * std::sin(t * 9.0f) : 0.0f);
            const float flash = en.hurtTimer > 0.0f ? 1.15f : 1.0f;
            tr.local.scale = en.size * glm::vec3(flash, en.windup > 0.0f ? 1.0f - 0.08f * std::sin(t * 30.0f) : 1.0f, flash);

            // Contact with the hero
            if (m_state != State::Playing || m_endTimer >= 0.0f) continue;
            const float reach = brute ? 1.25f : 0.9f;
            const float dx = pos.x - p.x;
            if (std::abs(dx) > reach || pos.y > p.y + (brute ? 2.0f : 1.0f) || pos.y + 0.9f < p.y) continue;
            const float awayFromEnemy = dx >= 0.0f ? 1.0f : -1.0f;
            const bool blocked = m_shielding && m_facing == -awayFromEnemy; // facing the enemy
            if (blocked) {
                en.push = -awayFromEnemy * (brute ? 6.0f : 8.0f);
                en.dir = -awayFromEnemy;
                if (brute && en.charge > 0.0f) {
                    en.charge = 0.0f;
                    en.stunTimer = 2.2f;
                    en.cooldown = 3.0f;
                    Message("Blocked! It's dazed - punch it!", 2.0f);
                    EMBER_INFO("Brute charge blocked at x={:.1f}", p.x);
                }
                m_vx = awayFromEnemy * 3.0f;
                Sfx("block", 0.9f);
                Shake(brute ? 0.5f : 0.15f);
                Burst(pos + glm::vec3(-awayFromEnemy * 0.45f, 0.55f, 0.0f), 25, {0.5f, 0.8f, 1.0f, 1.0f});
            } else if (m_invuln <= 0.0f && en.stunTimer <= 0.0f) {
                Hurt(en.damage, awayFromEnemy, brute ? "The Brute slams you!" : "A Crawler bites!");
            }
        }
    }

    // Spark Drone: hovers, drifts back and forth, and fires slow bolts at Gearpaw. Shield reflects them.
    void UpdateDrone(Entity e, TransformComponent& tr, EnemyComponent& en, float dt, float t, glm::vec3 pos) {
        glm::vec3& p = tr.local.position;
        if (p.x < en.minX) en.dir = 1.0f;
        if (p.x > en.maxX) en.dir = -1.0f;
        p.x += (en.dir * en.speed + en.push) * dt;
        en.push *= std::max(0.0f, 1.0f - dt * 4.0f);
        p.y = en.y + 0.15f * std::sin(t * 2.2f + p.x);
        const glm::vec3 chest = pos + glm::vec3(0, 0.5f, 0);
        const float dx = chest.x - p.x;
        const bool sees = std::abs(dx) < 8.0f && std::abs(chest.y - p.y) < 5.0f && m_state == State::Playing && m_endTimer < 0.0f;
        if (sees) en.fireTimer -= dt;
        const float warn = sees && en.fireTimer < 0.45f ? 1.0f : 0.0f; // swells before it fires
        tr.local.rotation = Yaw(dx > 0.0f ? 0.0f : 180.0f) * Roll(8.0f * std::sin(t * 3.0f));
        const float flash = en.hurtTimer > 0.0f ? 1.2f : 1.0f;
        tr.local.scale = glm::vec3(en.size * flash * (1.0f + 0.12f * warn * std::abs(std::sin(t * 25.0f))));
        if (Entity rotor = e.FindChild("Rotor")) rotor.Local().rotation = Yaw(t * 900.0f);
        if (sees && en.fireTimer <= 0.0f) {
            en.fireTimer = 2.6f;
            SpawnBolt(p + glm::vec3(dx > 0 ? 0.35f : -0.35f, -0.05f, 0.0f), glm::normalize(chest - p) * 4.2f);
            SfxAt("zap", p, 0.7f);
        }
        // Touching it (jumping into it) hurts unless the shield faces it
        if (m_state == State::Playing && std::abs(dx) < 0.6f && std::abs(chest.y - p.y) < 0.6f && m_invuln <= 0.0f) {
            if (m_shielding && m_facing * dx < 0.0f) en.push = -std::copysign(5.0f, dx);
            else Hurt(1, dx >= 0.0f ? 1.0f : -1.0f, "A Spark Drone zaps you!");
        }
    }

    void SpawnBolt(glm::vec3 at, glm::vec3 vel) {
        Entity b = m_world.CreateEntity("Bolt");
        b.Local().position = at;
        b.Add<BoltComponent>(BoltComponent{vel, 4.0f, false});
        Ball("BoltCore", {0, 0, 0}, glm::vec3(0.22f), m_boltMat, b);
        b.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {0.4f, 0.8f, 1.0f}, 3.0f, 2.5f, 0.0f});
    }

    // Bolts, vents, bananas, clouds, birds.
    void UpdateWorldBits(float dt) {
        if (!m_player.Valid() || dt <= 0.0f) return;
        const glm::vec3 pos = m_player.Local().position;
        const glm::vec3 chest = pos + glm::vec3(0, 0.5f, 0);
        const float t = float(m_world.Time());
        const bool playing = m_state == State::Playing && m_endTimer < 0.0f;

        // Bolts
        std::vector<entt::entity> dead;
        for (auto [e, tr, b] : m_world.View<TransformComponent, BoltComponent>().each()) {
            tr.local.position += b.vel * dt;
            const glm::vec3 bp = tr.local.position;
            b.life -= dt;
            bool gone = b.life <= 0.0f || (bp.y < GroundTopAt(bp.x) - 0.1f && bp.y > GroundTopAt(bp.x) - 3.0f);
            if (!gone && !b.friendly && playing && glm::length(bp - chest) < 0.5f) {
                if (m_shielding && m_facing * b.vel.x < 0.0f) { // reflected!
                    b.vel = -b.vel * 1.5f;
                    b.friendly = true;
                    b.life = 3.0f;
                    tr.local.position += b.vel * 0.05f;
                    Sfx("block", 0.8f, 1.3f);
                    Burst(bp, 20, {0.5f, 0.85f, 1.0f, 1.0f});
                    ComboText("Reflected!");
                } else {
                    gone = true;
                    if (m_invuln <= 0.0f) Hurt(1, b.vel.x >= 0.0f ? 1.0f : -1.0f, "Zapped by a Spark Drone!");
                }
            }
            if (!gone && b.friendly) {
                for (auto [ee, et, en] : m_world.View<TransformComponent, EnemyComponent>().each()) {
                    const float yOff = en.kind == EnemyComponent::Kind::Drone ? 0.0f : 0.5f;
                    if (std::abs(et.local.position.x - bp.x) < 0.7f && std::abs(et.local.position.y + yOff - bp.y) < 0.8f) {
                        static constexpr AttackMove kBolt = {"Reflected Bolt", "", 0, 1, 1, 0, 1, 0, 0, 5.0f, 0};
                        DamageEnemy(Entity(ee, &m_world), en, kBolt, b.vel.x > 0 ? 1.0f : -1.0f, bp);
                        gone = true;
                        break;
                    }
                }
            }
            if (gone) dead.push_back(e);
        }
        for (entt::entity e : dead) {
            Entity b(e, &m_world);
            if (!b.Valid()) continue;
            Burst(b.Local().position, 10, {0.5f, 0.85f, 1.0f, 1.0f});
            m_world.DestroyEntity(b);
        }

        // Steam vents: puff a warning, then blast. Standing in the blast hurts and throws you up.
        for (auto [e, tr, v] : m_world.View<TransformComponent, VentComponent>().each()) {
            const float phase = std::fmod(t + v.offset, v.period);
            const bool on = phase < v.on, warn = phase > v.period - 0.7f;
            Entity jet = Entity(e, &m_world).FindChild("Steam");
            if (jet.Valid()) {
                auto& fx = jet.Get<ParticleEmitterComponent>();
                fx.emitting = on || warn;
                fx.rate = on ? 70.0f : 8.0f;
                fx.velocity = {0.0f, on ? 7.0f : 1.5f, 0.0f};
            }
            if (on && !v.wasOn) SfxAt("vent", tr.local.position, 0.6f);
            v.wasOn = on;
            const glm::vec3 vp = tr.local.position;
            if (on && playing && std::abs(pos.x - vp.x) < 0.55f && pos.y > vp.y - 0.3f && pos.y < vp.y + 2.2f && m_invuln <= 0.0f && m_hang == Hang::None)
                Hurt(1, pos.x >= vp.x ? 1.0f : -1.0f, "Scalded by steam!");
        }

        // Bananas: bob and spin; picked up only when Gearpaw is missing a heart
        std::vector<entt::entity> eaten;
        for (auto [e, tr, b] : m_world.View<TransformComponent, BananaComponent>().each()) {
            tr.local.position = b.base + glm::vec3(0, 0.1f * std::sin(t * 2.0f + b.phase), 0);
            tr.local.rotation = Yaw(t * 70.0f + b.phase * 30.0f);
            if (playing && m_hearts < kMaxHearts && glm::length(tr.local.position - chest) < 0.85f) eaten.push_back(e);
        }
        for (entt::entity e : eaten) {
            Entity b(e, &m_world);
            ++m_hearts;
            Burst(b.Local().position, 25, {1.0f, 0.9f, 0.3f, 1.0f});
            m_world.DestroyEntity(b);
            Sfx("banana", 0.8f);
            ComboText("+1 heart");
            EMBER_INFO("Ate a banana: {} hearts", m_hearts);
        }

        // Sky life
        for (auto [e, tr, c] : m_world.View<TransformComponent, CloudComponent>().each()) {
            tr.local.position.x += c.speed * dt;
            if (tr.local.position.x > 150.0f) tr.local.position.x = -40.0f;
        }
        for (auto [e, tr, b] : m_world.View<TransformComponent, BirdComponent>().each()) {
            tr.local.position.x += b.speed * dt;
            tr.local.position.y += 0.3f * std::sin(t * 1.3f + b.phase) * dt;
            if (tr.local.position.x > 150.0f) tr.local.position.x = -40.0f;
            const float flap = 35.0f * std::sin(t * 9.0f + b.phase);
            for (Entity w : Entity(e, &m_world).Children())
                w.Local().rotation = Roll(w.Local().position.x > 0 ? -flap : flap);
        }
    }

    // ======================================================================================
    // Villagers and dialogue
    // ======================================================================================
    int NearestNpc(glm::vec3 pos) {
        int best = -1;
        float bestD = 1.9f;
        for (auto [e, t, n] : m_world.View<TransformComponent, NpcComponent>().each()) {
            const float d = std::abs(t.local.position.x - pos.x);
            if (d < bestD && std::abs(pos.y - t.local.position.y) < 1.5f) bestD = d, best = n.id;
        }
        return best;
    }

    void UpdateNpcs(float) {
        const float t = float(m_world.Time());
        const float px = m_player.Valid() ? m_player.Local().position.x : 0.0f;
        for (auto [e, tr, n] : m_world.View<TransformComponent, NpcComponent>().each()) {
            Entity body = Entity(e, &m_world).FindChild("Body");
            if (!body.Valid()) continue;
            // Placeholder idle: breathe, and turn a little toward Gearpaw when close.
            const float near = std::clamp(1.0f - std::abs(px - tr.local.position.x) / 5.0f, 0.0f, 1.0f);
            const float look = (px > tr.local.position.x ? 1.0f : -1.0f) * 35.0f * near;
            const float breathe = 1.0f + 0.012f * std::sin(t * 2.2f + float(n.id));
            body.Local().rotation = glm::slerp(body.Local().rotation, Yaw(n.baseYaw + look), 0.08f);
            const float h = body.Local().scale.x;
            body.Local().scale = glm::vec3(h, h * breathe, h);
        }
    }

    void BeginTalk(int id) {
        m_talkNpc = id;
        m_talkLine = 0;
        m_talkChars = 0.0f;
        SetState(State::Talking);
    }

    void EndTalk() {
        if (m_talkNpc >= 0) {
            m_talked[m_talkNpc] = true;
            if (m_talkNpc == 0 && !m_tonicGiven) {
                m_tonicGiven = true;
                m_hearts = kMaxHearts;
            }
        }
        m_talkNpc = -1;
        SetState(State::Playing);
    }

    void UpdateTalking(float dt) {
        if (m_talkNpc < 0) return EndTalk();
        const auto& lines = m_npcs[m_talkNpc].lines;
        const int before = int(m_talkChars);
        m_talkChars += dt * 55.0f;
        if (int(m_talkChars) / 3 != before / 3 && before < int(lines[m_talkLine].size())) Sfx("talk", 0.25f, m_talkNpc == 1 ? 0.8f : (m_talkNpc == 2 ? 1.25f : 0.95f));
        const bool next = Input::WasKeyPressed(SDL_SCANCODE_E) || Input::WasKeyPressed(SDL_SCANCODE_SPACE) ||
                          Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasMousePressed(MouseButton::Left) || m_playtest;
        if (!next) return;
        if (m_talkChars < float(lines[m_talkLine].size())) m_talkChars = 1e6f; // finish the line first
        else if (++m_talkLine >= int(lines.size())) EndTalk();
        else m_talkChars = 0.0f;
    }

    // ======================================================================================
    // Presentation: the hero's placeholder animation and the side-on camera
    // ======================================================================================
    void AnimateHero(float dt) {
        if (!m_heroPivot.Valid()) return;
        const auto& cc = m_player.Get<CharacterControllerComponent>();
        const float t = float(m_world.Time());
        // His own movement, not his speed in the world: riding the moving platform carries him along,
        // but he should stand still on it unless the player is moving him.
        const float speed = std::abs(cc.onGround ? m_vx : cc.velocity.x);

        if (m_animated && !m_previewClip.empty()) { // --clip NAME: show one clip, side-on, for checking it
            auto& anim = m_hero.Get<AnimatorComponent>();
            if (anim.CurrentClip() != m_previewClip) anim.Play(m_previewClip, 0.0f);
            m_heroPivot.Local().rotation = Yaw(m_previewYaw);
            return;
        }
        // Turn to face the way we're going (three-quarter view).
        m_yaw += (m_facing * kHeroTurn - m_yaw) * std::min(1.0f, dt * 14.0f);
        // Skeletal animation: idle (walk clip held on its first frame), walk, run; slowed in the air.
        if (m_animated) {
            auto& anim = m_hero.Get<AnimatorComponent>();
            // Ledge hang and climb take priority over everything else.
            if (m_hangStarted) {
                anim.loop = true;
                anim.Play(kClipHang, 0.1f);
                anim.speed = 1.0f;
                m_action = Action::Hang;
            } else if (m_climbStarted) {
                anim.loop = false;
                anim.Play(kClipJump, 0.08f);
                anim.SetTime(0.3f);
                anim.speed = 1.3f;
                m_action = Action::Hang;
            }
            m_hangStarted = m_climbStarted = false;
            if (m_action == Action::Hang && m_hang == Hang::None) m_action = Action::None, m_jumpStarted = false;
            // One-shot actions first: punch and jump take over the body for a moment.
            if (m_action == Action::Hang) {
                // (hanging or climbing: nothing else plays)
            } else if (m_attackStarted && m_currentMove) { // a combo hit or the Ground Pound
                const AttackMove& mv = *m_currentMove;
                m_action = Action::Attack, m_actionLeft = mv.Duration();
                anim.loop = false;
                anim.Play(mv.clip, 0.06f);
                anim.SetTime(mv.from);
                anim.speed = mv.rate;
            } else if (m_jumpStarted && m_action != Action::Attack) {
                m_action = Action::Jump, m_actionLeft = 0.25f;
                anim.loop = false;
                anim.Play(kClipJump, 0.08f);
                anim.SetTime(kJumpClipFrom);
                anim.speed = kJumpClipRate;
            }
            m_jumpStarted = m_attackStarted = false;
            m_actionLeft -= dt;
            if (m_action == Action::Attack && m_slamState == SlamState::Falling) { // hang fist-down until he lands
                if (anim.Time() >= kSlam.hitAt - 0.05f) anim.speed = 0.0f;
                m_actionLeft = 1.0f;
            } else if (m_action == Action::Attack && m_slamState == SlamState::Landing && anim.speed == 0.0f) {
                anim.speed = kSlam.rate;
                m_actionLeft = (kSlam.to - kSlam.hitAt) / kSlam.rate;
            }
            if (m_action == Action::Jump && m_actionLeft <= 0.0f && cc.onGround) m_action = Action::None;
            if (m_action == Action::Attack && m_actionLeft <= 0.0f && !Attacking()) m_action = Action::None;

            if (m_action == Action::None && m_hang == Hang::None) {
                anim.loop = true;
                const char* want = kClipRun;
                float rate = 1.0f, at = -1.0f;
                const bool still = cc.onGround && speed < 0.35f;
                if (!cc.onGround) want = kClipRun, rate = 0.35f;                        // fell off a ledge
                else if (still && m_shielding) want = kClipGuard, rate = 0.0f, at = kGuardClipTime;
                else if (still) want = kClipWalk, rate = 0.0f, at = 0.0f;                // neutral stance
                else if (speed < 3.2f || m_shielding) want = kClipWalk, rate = std::clamp(speed / kClipWalkSpeed, 0.6f, 1.8f);
                else want = kClipRun, rate = std::clamp(speed / kClipRunSpeed, 0.7f, 1.4f);
                const bool held = at >= 0.0f;
                if (anim.CurrentClip() != want || (held && !m_wasHeld)) {
                    anim.Play(want, 0.18f);
                    if (held) anim.SetTime(at);
                }
                anim.speed = rate;
                m_wasHeld = held;
            } else {
                m_wasHeld = false;
            }
        }
        // Without a rig: bob and sway with speed; lean into the run; tilt in the air.
        m_runPhase += dt * (4.0f + speed * 1.6f);
        const float run = std::clamp(speed / kRunSpeed, 0.0f, 1.0f) * (cc.onGround ? 1.0f : 0.0f) * (m_animated ? 0.0f : 1.0f);
        const float bob = std::abs(std::sin(m_runPhase)) * 0.09f * run + 0.015f * std::sin(t * 2.0f) * (1.0f - run) * (m_animated ? 0.0f : 1.0f);
        const float lean = -m_facing * (8.0f * run + (cc.onGround ? 0.0f : std::clamp(cc.velocity.y * 1.5f, -8.0f, 8.0f)));
        const float sway = std::sin(m_runPhase) * 5.0f * run;
        m_squash *= std::max(0.0f, 1.0f - dt * 10.0f);
        const float shieldCrouch = m_shielding ? 0.06f : 0.0f;

        m_heroPivot.Local().position = {0.0f, bob - shieldCrouch, 0.0f};
        m_heroPivot.Local().rotation = Roll(lean) * Yaw(m_yaw) * glm::angleAxis(glm::radians(sway), glm::vec3(0, 0, 1));
        m_heroPivot.Local().scale = glm::vec3(1.0f + m_squash * 0.5f, 1.0f - m_squash - shieldCrouch, 1.0f + m_squash * 0.5f);
        if (m_hang == Hang::Hanging && m_animated) {
            // Hang from the hand: the grip stays on the ledge lip while the body swings gently under it.
            const float dir = m_hangLedge.dir;
            const float settle = std::exp(-m_hangTime * 2.5f);  // swing from the catch dies down...
            const float swing = kHangTilt + 14.0f * settle * std::sin(m_hangTime * 6.0f) + 2.5f * std::sin(t * 1.8f); // ...to a slow sway
            m_yaw = dir * 80.0f;
            const glm::quat rot = Roll(dir * swing) * Yaw(m_yaw);
            const glm::vec3 gripWorld{m_hangLedge.x + dir * 0.06f, m_hangLedge.top + 0.02f, 0.15f};
            const glm::vec3 grip = rot * (kHangGripModel * m_heroScale);
            m_heroPivot.Local().rotation = rot;
            m_heroPivot.Local().scale = glm::vec3(1.0f);
            m_heroPivot.Local().position = gripWorld - grip - m_player.Local().position;
        }
        if (m_invuln > 0.0f && m_state == State::Playing) // blink while invulnerable
            m_hero.Local().scale = glm::vec3(std::fmod(m_invuln, 0.16f) < 0.08f ? m_heroScale : 0.0f);
        else
            m_hero.Local().scale = glm::vec3(m_heroScale);

        // Piston fist: shoots out along the facing direction during the punch.
        // Piston fist placeholder: only without a rig (the animated arm does the real punch).
        float punch = 0.0f;
        if (!m_animated && m_comboStep >= 0) {
            const AttackMove& mv = kCombo[m_comboStep];
            punch = std::clamp(1.0f - std::abs(m_attackTime - mv.HitTime()) / 0.12f, 0.0f, 1.0f);
        }
        m_fist.Local().scale = glm::vec3(punch > 0.01f ? 0.7f : 0.0f);
        m_fist.Local().rotation = glm::inverse(Yaw(m_yaw)) * Yaw(m_facing > 0 ? 0.0f : 180.0f);
        m_fist.Local().position = glm::inverse(Yaw(m_yaw)) * glm::vec3(m_facing * (0.25f + 0.5f * punch), 0.5f, 0.1f);

        // Shield: pops out in front while held.
        m_shieldOut += ((m_shielding ? 1.0f : 0.0f) - m_shieldOut) * std::min(1.0f, dt * 18.0f);
        m_shield.Local().scale = glm::vec3(m_shieldOut);
        m_shield.Local().position = {m_facing * 0.42f, 0.5f, 0.2f};
        m_shield.Local().rotation = Yaw(m_facing > 0 ? 0.0f : 180.0f) * glm::angleAxis(glm::radians(t * 90.0f), glm::vec3(1, 0, 0)); // spins like a gear

        // Dust while running on the ground
        m_dustTimer -= dt;
        if (cc.onGround && speed > 4.0f && m_dustTimer <= 0.0f) {
            m_dust.Get<ParticleEmitterComponent>().Burst(3);
            m_dustTimer = 0.15f;
        }
    }

    void UpdateCamera(float dt) {
        if (!m_camera.Valid() || !m_player.Valid()) return;
        const glm::vec3 pos = m_player.Local().position;
        const auto& cc = m_player.Get<CharacterControllerComponent>();
        // Look ahead in the direction of travel; follow height loosely (only snap to ground level changes).
        // On a ledge the camera stays back on his side of the wall, or the wall would hide him.
        const float leadTarget = m_hang != Hang::None ? -m_hangLedge.dir * 1.6f : m_facing * 2.2f;
        m_camLead += (leadTarget - m_camLead) * std::min(1.0f, dt * (m_hang != Hang::None ? 4.0f : 2.0f));
        if (cc.onGround || m_hang != Hang::None || pos.y < m_camPos.y - 1.5f || pos.y > m_camPos.y + 2.5f) m_camGroundY = pos.y;
        const float k = std::min(1.0f, dt * 6.0f);
        m_camPos.x += (pos.x + m_camLead - m_camPos.x) * k;
        m_camPos.y += (m_camGroundY - m_camPos.y) * std::min(1.0f, dt * 3.0f);
        if (m_state == State::Talking && m_talkNpc >= 0) { // frame the conversation
            for (auto [e, t, n] : m_world.View<TransformComponent, NpcComponent>().each())
                if (n.id == m_talkNpc) m_camPos.x += ((pos.x + t.local.position.x) * 0.5f - m_camPos.x) * k;
        }
        const float zoom = !m_previewClip.empty() ? 5.0f : (m_state == State::Talking ? 6.0f : 8.8f);
        m_camDist += (zoom - m_camDist) * std::min(1.0f, dt * 3.0f);
        if (!m_previewClip.empty()) { // clip preview: locked on Gearpaw, close up
            const glm::vec3 f = pos + glm::vec3(0.0f, 0.7f, 0.0f), e = f + glm::vec3(0.0f, 0.2f, 3.6f);
            m_camera.Local().position = e;
            m_camera.Local().rotation = glm::quatLookAt(glm::normalize(f - e), glm::vec3(0, 1, 0));
            return;
        }
        m_camTalkDrop += ((m_state == State::Talking ? 1.0f : 0.0f) - m_camTalkDrop) * std::min(1.0f, dt * 3.0f);
        const glm::vec3 focus{m_camPos.x, m_camPos.y + 1.4f - 0.9f * m_camTalkDrop, 0.0f}; // talking: characters above the box
        const glm::vec3 eye = focus + glm::vec3(0.0f, m_camDist * 0.1f, m_camDist);
        const float st = float(SDL_GetTicks()) * 0.001f;
        const glm::vec3 shake = m_shake * m_shake * glm::vec3(std::sin(st * 53.0f), std::sin(st * 47.0f + 1.3f), 0.0f) * 0.35f;
        m_camera.Local().position = eye + shake;
        m_camera.Local().rotation = glm::quatLookAt(glm::normalize(focus - eye), glm::vec3(0, 1, 0));
    }

    void Win() {
        m_finalTime = m_elapsed;
        if (m_settings.bestTime <= 0.0f || m_finalTime < m_settings.bestTime) m_settings.bestTime = m_finalTime;
        m_settings.bestGears = std::max(m_settings.bestGears, m_gears);
        SaveSettings();
        EMBER_INFO("WIN: workshop reached in {}, {}/{} gears, {} enemies scrapped, {} falls, {} hearts left", FormatTime(m_finalTime),
                   m_gears, m_gearTotal, m_scrapped, m_falls, m_hearts);
        SetState(State::Won);
        Sfx("win", 0.9f);
        if (m_playtest) Quit();
    }

    // ======================================================================================
    // Automated playtest: a bot plays the level with the same controls a player has.
    // Run right; jump at pits and walls; punch Crawlers; shield against the Brute's charge
    // and punch it while it's dazed; wait for the moving platform. Proves the level can be finished.
    // ======================================================================================
    Controls m_botControls;
    float m_botLog = 0.0f, m_botStuck = 0.0f, m_botLastX = 0.0f;
    bool m_botTalked = false;

    bool SolidBelow(float x, float fromY) {
        return m_world.GetPhysics().Raycast({x, fromY + 0.5f, 0.0f}, {0, -1, 0}, 3.0f, m_player).has_value();
    }

    void RunBot(float dt) {
        Controls c;
        const glm::vec3 pos = m_player.Local().position;
        const auto& cc = m_player.Get<CharacterControllerComponent>();
        c.move = 1.0f;
        // Chat with the smith once on the way (exercises dialogue).
        if (!m_botTalked && m_nearNpc == 1) {
            m_botTalked = true;
            c.talkPressed = true;
        }
        // Enemies ahead
        for (auto [e, t, en] : m_world.View<TransformComponent, EnemyComponent>().each()) {
            const float dx = t.local.position.x - pos.x;
            if (std::abs(t.local.position.y - pos.y) > 1.2f) continue;
            if (en.kind == EnemyComponent::Kind::Brute) {
                if (dx > 0.0f && dx < 6.0f && (en.windup > 0.0f || en.charge > 0.0f)) c.shieldHeld = true, c.move = 0.0f;
                else if (en.stunTimer > 0.0f && dx > 0.0f) c.move = dx > 1.6f ? 1.0f : 0.0f, c.punchPressed = dx < 2.2f;
                else if (dx > 0.0f && dx < 8.0f) c.move = 0.0f, c.shieldHeld = dx < 3.0f; // wait for it to come
            } else if (dx > -0.3f && dx < 1.7f) {
                c.punchPressed = true;
                c.move = dx < 1.1f ? 0.0f : 0.4f;
            }
        }
        // The moving platform: wait at the edge until it docks, ride it, step off at the far end.
        if (Entity plat = m_world.Find("Platform")) {
            const float px = plat.Local().position.x;
            if (pos.x > 58.5f && pos.x < 60.0f) c.move = px < 61.6f ? 1.0f : 0.0f;          // board when docked
            else if (pos.x >= 60.0f && pos.x < 71.9f && cc.onGround) {                      // riding
                const float rel = pos.x - px;
                c.move = px > 70.4f ? 1.0f : (rel < -0.3f ? 0.5f : (rel > 0.3f ? -0.5f : 0.0f));
            }
        }
        // Pits and walls
        if (cc.onGround && c.move > 0.0f) {
            const bool pit = !SolidBelow(pos.x + 1.1f, pos.y) && !(pos.x > 58.0f && pos.x < 72.0f);
            const bool wall = m_world.GetPhysics().Raycast(pos + glm::vec3(0, 0.45f, 0), {1, 0, 0}, 0.9f, m_player).has_value();
            if (pit || wall) c.jumpPressed = true;
        }
        // Steam vents: wait until the one ahead has blown, then go
        const float tnow = float(m_world.Time());
        for (auto [e, tr, v] : m_world.View<TransformComponent, VentComponent>().each()) {
            const float dx = tr.local.position.x - pos.x;
            if (dx < -0.7f || dx > 2.6f || std::abs(tr.local.position.y - pos.y) > 1.0f) continue;
            const float phase = std::fmod(tnow + v.offset, v.period);
            const float untilOn = v.period - phase;
            if (phase < v.on + 0.1f || untilOn < 1.0f) c.move = dx < 0.0f ? 1.0f : 0.0f; // blowing or about to: hold back
        }
        // Bolts coming at it: shield up
        for (auto [e, tr, b] : m_world.View<TransformComponent, BoltComponent>().each()) {
            const float dx = tr.local.position.x - pos.x;
            if (!b.friendly && std::abs(dx) < 3.0f && dx * b.vel.x < 0.0f && std::abs(tr.local.position.y - pos.y - 0.5f) < 1.5f) {
                c.shieldHeld = true;
                c.move = 0.0f;
                if (dx * m_facing < 0.0f) m_facing = -m_facing; // turn to face it
            }
        }
        if (m_hang == Hang::Hanging) c.jumpPressed = true; // climb up whatever it caught
        // Stuck? hop.
        m_botStuck = std::abs(pos.x - m_botLastX) < 0.01f && c.move > 0.0f ? m_botStuck + dt : 0.0f;
        m_botLastX = pos.x;
        if (m_botStuck > 1.0f) c.jumpPressed = true, m_botStuck = 0.0f;
        if ((m_botLog += dt) > 5.0f) {
            m_botLog = 0.0f;
            EMBER_INFO("Playtest t={:.0f}s: x={:.1f} y={:.1f}, {} hearts, {}/{} gears, {} scrapped", m_elapsed, pos.x, pos.y, m_hearts,
                       m_gears, m_gearTotal, m_scrapped);
        }
        if (m_elapsed > 240.0f) {
            EMBER_WARN("Playtest: gave up after 4 minutes at x={:.1f}", pos.x);
            Quit();
        }
        m_botControls = c;
    }

    // ======================================================================================
    // Settings + best (saved in the per-user folder)
    // ======================================================================================
    struct Settings {
        bool fullscreen = false;
        float volume = 0.8f;
        float bestTime = 0.0f;
        int bestGears = 0;
    } m_settings;

    void LoadSettings() {
        std::ifstream in(UserDir() / "save.json");
        if (!in) return;
        try {
            const json j = json::parse(in);
            m_settings.fullscreen = j.value("fullscreen", m_settings.fullscreen);
            m_settings.volume = j.value("volume", m_settings.volume);
            m_settings.bestTime = j.value("bestTime", m_settings.bestTime);
            m_settings.bestGears = j.value("bestGears", m_settings.bestGears);
        } catch (const std::exception& e) {
            EMBER_WARN("Ignoring a damaged save file: {}", e.what());
        }
    }
    void SaveSettings() {
        if (m_playtest) return;
        std::ofstream out(UserDir() / "save.json");
        out << json{{"fullscreen", m_settings.fullscreen}, {"volume", m_settings.volume}, {"bestTime", m_settings.bestTime}, {"bestGears", m_settings.bestGears}}.dump(2);
    }

    // ======================================================================================
    // UI (Dear ImGui)
    // ======================================================================================
    ImFont* m_fontBody = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontTitle = nullptr;
    ImFont* m_fontHeader = nullptr;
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
        cfg.OversampleH = 2;
        auto add = [&](std::vector<std::uint8_t>& ttf, float size) -> ImFont* {
            if (ttf.empty()) return io.Fonts->AddFontDefault();
            return io.Fonts->AddFontFromMemoryTTF(ttf.data(), int(ttf.size()), size, &cfg);
        };
        m_fontBody = add(m_bodyTtf, 30.0f);
        m_fontSmall = add(m_bodyTtf, 23.0f);
        m_fontHeader = add(m_titleTtf, 56.0f);
        m_fontTitle = add(m_titleTtf, 120.0f);

        ImGuiStyle& s = ImGui::GetStyle();
        ImGui::StyleColorsDark();
        s.WindowRounding = 14.0f;
        s.FrameRounding = 10.0f;
        s.WindowPadding = ImVec2(28, 24);
        s.FramePadding = ImVec2(14, 8);
        s.ItemSpacing = ImVec2(12, 12);
        s.WindowBorderSize = 0.0f;
        ImVec4* c = s.Colors;
        c[ImGuiCol_WindowBg] = ImVec4(0.12f, 0.08f, 0.05f, 0.9f);
        c[ImGuiCol_Button] = ImVec4(0.62f, 0.42f, 0.15f, 1.0f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.8f, 0.56f, 0.2f, 1.0f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.95f, 0.7f, 0.3f, 1.0f);
        c[ImGuiCol_CheckMark] = ImVec4(0.95f, 0.7f, 0.3f, 1.0f);
    }

    static void ShadowText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 color, const std::string& text,
                           float wrap = 0.0f) {
        const ImU32 shadow = IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) & 0xFF) & 0xB0FFFFFF;
        dl->AddText(font, size, ImVec2(pos.x + 2, pos.y + 2), shadow, text.c_str(), nullptr, wrap);
        dl->AddText(font, size, pos, color, text.c_str(), nullptr, wrap);
    }
    static ImVec2 TextSize(ImFont* font, float size, const std::string& text) { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()); }
    void CenteredText(ImDrawList* dl, ImFont* font, float size, float y, ImU32 color, const std::string& text) {
        const ImVec2 ts = TextSize(font, size, text);
        ShadowText(dl, font, size, ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, y), color, text);
    }
    bool BigButton(const char* label, float width) {
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - width) * 0.5f);
        return ImGui::Button(label, ImVec2(width, 0));
    }
    // World position -> screen pixels (false if behind the camera).
    bool ToScreen(glm::vec3 world, ImVec2& out) {
        glm::mat4 view, proj;
        glm::vec3 eye;
        if (!m_world.CameraMatrices(GetWindow().AspectRatio(), view, proj, eye)) return false;
        const glm::vec4 clip = proj * view * glm::vec4(world, 1.0f);
        if (clip.w <= 0.0f) return false;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        out = ImVec2((clip.x / clip.w * 0.5f + 0.5f) * screen.x, (0.5f - clip.y / clip.w * 0.5f) * screen.y);
        return true;
    }

    static void Heart(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
        dl->AddCircleFilled(ImVec2(c.x - r * 0.5f, c.y - r * 0.2f), r * 0.55f, col, 20);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.5f, c.y - r * 0.2f), r * 0.55f, col, 20);
        dl->AddTriangleFilled(ImVec2(c.x - r * 1.03f, c.y - r * 0.05f), ImVec2(c.x + r * 1.03f, c.y - r * 0.05f), ImVec2(c.x, c.y + r * 1.0f), col);
    }
    static void Cog(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float spin) {
        for (int i = 0; i < 8; ++i) {
            const float a = spin + float(i) * glm::pi<float>() / 4.0f;
            const ImVec2 d(std::cos(a), std::sin(a)), s(-d.y, d.x);
            const float w = r * 0.22f;
            dl->AddQuadFilled(ImVec2(c.x + d.x * r * 0.6f - s.x * w, c.y + d.y * r * 0.6f - s.y * w),
                              ImVec2(c.x + d.x * r * 1.15f - s.x * w, c.y + d.y * r * 1.15f - s.y * w),
                              ImVec2(c.x + d.x * r * 1.15f + s.x * w, c.y + d.y * r * 1.15f + s.y * w),
                              ImVec2(c.x + d.x * r * 0.6f + s.x * w, c.y + d.y * r * 0.6f + s.y * w), col);
        }
        dl->AddCircleFilled(c, r * 0.8f, col, 24);
        dl->AddCircleFilled(c, r * 0.3f, IM_COL32(60, 40, 20, 255), 16);
    }

    void DrawUi() {
        const ImGuiIO& io = ImGui::GetIO();
        const float k = io.FontGlobalScale;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const ImVec2 screen = io.DisplaySize;
        if (m_flash > 0.0f) dl->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(200, 30, 10, int(80 * m_flash)));
        if (m_state == State::Playing || m_state == State::Paused || m_state == State::Talking) DrawHud(dl, k);
        if (m_state == State::Talking) DrawDialogue(dl, k);
        if (m_state == State::Title) DrawTitle(dl, k);
        if (m_state == State::Paused) DrawPause(k);
        if (m_state == State::Won) DrawEnd(dl, k);
    }

    void DrawHud(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        for (int i = 0; i < kMaxHearts; ++i) {
            const ImVec2 c((40.0f + 44.0f * float(i)) * k, 42.0f * k);
            Heart(dl, ImVec2(c.x + 2, c.y + 2), 17 * k, IM_COL32(0, 0, 0, 120));
            Heart(dl, c, 17 * k, i < m_hearts ? IM_COL32(230, 60, 60, 255) : IM_COL32(80, 60, 60, 200));
        }
        const ImVec2 cog(40 * k, 96 * k);
        Cog(dl, cog, 16 * k, IM_COL32(230, 175, 70, 255), float(m_world.Time()));
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(66 * k, 78 * k), IM_COL32(255, 240, 210, 255), std::format("{} / {}", m_gears, m_gearTotal));
        const std::string t = FormatTime(m_elapsed);
        const ImVec2 tt = TextSize(m_fontBody, 30.0f * k, t);
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(screen.x - tt.x - 30 * k, 26 * k), IM_COL32(240, 240, 250, 255), t);

        if (m_messageTimer > 0.0f && m_state == State::Playing) {
            const int a = int(255 * std::min(1.0f, m_messageTimer * 2.0f));
            CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.16f, IM_COL32(255, 225, 160, a), m_message);
        }
        // Combo callouts float above Gearpaw
        if (m_comboTextTimer > 0.0f && m_state == State::Playing) {
            ImVec2 p;
            const float rise = (0.9f - m_comboTextTimer) * 0.5f;
            if (ToScreen(m_player.Local().position + glm::vec3(0, 1.5f + rise, 0), p)) {
                const ImVec2 ts = TextSize(m_fontHeader, 34.0f * k, m_comboText);
                const int a = int(255 * std::min(1.0f, m_comboTextTimer * 3.0f));
                ShadowText(dl, m_fontHeader, 34.0f * k, ImVec2(p.x - ts.x * 0.5f, p.y), IM_COL32(255, 200, 90, a), m_comboText);
            }
        }
        // "E Talk" over a nearby villager
        if (m_state == State::Playing && m_nearNpc >= 0)
            for (auto [e, tr, n] : m_world.View<TransformComponent, NpcComponent>().each()) {
                if (n.id != m_nearNpc) continue;
                ImVec2 p;
                if (!ToScreen(tr.local.position + glm::vec3(0, 2.2f, 0), p)) break;
                const std::string label = std::format("E  Talk to {}", m_npcs[n.id].name);
                const ImVec2 ts = TextSize(m_fontSmall, 23.0f * k, label);
                dl->AddRectFilled(ImVec2(p.x - ts.x * 0.5f - 12 * k, p.y - 6 * k), ImVec2(p.x + ts.x * 0.5f + 12 * k, p.y + ts.y + 6 * k),
                                  IM_COL32(30, 20, 10, 200), 10 * k);
                ShadowText(dl, m_fontSmall, 23.0f * k, ImVec2(p.x - ts.x * 0.5f, p.y), IM_COL32(255, 230, 170, 255), label);
            }
        if (m_state == State::Playing)
            ShadowText(dl, m_fontSmall, 21.0f * k, ImVec2(30 * k, screen.y - 40 * k), IM_COL32(255, 250, 240, 235),
                   "A/D move   Space jump   J punch (x3 combo)   S+J in air: ground pound   K shield (reflects bolts)   E talk   Esc pause");
    }

    void DrawDialogue(ImDrawList* dl, float k) {
        if (m_talkNpc < 0) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const Npc& npc = m_npcs[m_talkNpc];
        const float w = std::min(screen.x - 80 * k, 1100 * k), h = 160 * k;
        const ImVec2 a((screen.x - w) * 0.5f, screen.y - h - 34 * k), b(a.x + w, a.y + h);
        dl->AddRectFilled(ImVec2(a.x + 4, a.y + 6), ImVec2(b.x + 4, b.y + 6), IM_COL32(0, 0, 0, 90), 16 * k);
        dl->AddRectFilled(a, b, IM_COL32(40, 27, 16, 235), 16 * k);
        dl->AddRect(a, b, IM_COL32(210, 160, 70, 255), 16 * k, 0, 3 * k);
        // Name plate
        const std::string name = npc.name;
        const ImVec2 ns = TextSize(m_fontHeader, 36.0f * k, name);
        dl->AddRectFilled(ImVec2(a.x + 24 * k, a.y - 26 * k), ImVec2(a.x + 48 * k + ns.x, a.y + 22 * k), IM_COL32(210, 160, 70, 255), 10 * k);
        dl->AddText(m_fontHeader, 36.0f * k, ImVec2(a.x + 36 * k, a.y - 22 * k), IM_COL32(45, 28, 12, 255), name.c_str());
        ShadowText(dl, m_fontSmall, 20.0f * k, ImVec2(a.x + 60 * k + ns.x, a.y - 10 * k), IM_COL32(230, 210, 170, 230), npc.role);
        // The line, typed out
        const std::string& line = npc.lines[m_talkLine];
        const std::string shown = line.substr(0, std::min(line.size(), std::size_t(m_talkChars)));
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(a.x + 36 * k, a.y + 42 * k), IM_COL32(255, 245, 225, 255), shown, w - 72 * k);
        const int pulse = int(150 + 100 * std::sin(float(m_world.Time()) * 5.0f));
        const std::string more = m_talkLine + 1 < int(npc.lines.size()) ? "E  next" : "E  close";
        const ImVec2 ms = TextSize(m_fontSmall, 22.0f * k, more);
        ShadowText(dl, m_fontSmall, 22.0f * k, ImVec2(b.x - ms.x - 26 * k, b.y - 38 * k), IM_COL32(255, 220, 140, pulse), more);
    }

    void DrawTitle(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(screen.x, screen.y * 0.5f), IM_COL32(20, 10, 0, 150), IM_COL32(20, 10, 0, 150),
                                    IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
        dl->AddRectFilledMultiColor(ImVec2(0, screen.y * 0.62f), ImVec2(screen.x, screen.y), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                    IM_COL32(20, 10, 0, 190), IM_COL32(20, 10, 0, 190));
        const float spin = float(m_world.Time());
        const ImVec2 ts = TextSize(m_fontTitle, 120.0f * k, "GEARPAW");
        Cog(dl, ImVec2((screen.x - ts.x) * 0.5f - 70 * k, screen.y * 0.1f + 62 * k), 42 * k, IM_COL32(230, 175, 70, 255), spin);
        Cog(dl, ImVec2((screen.x + ts.x) * 0.5f + 70 * k, screen.y * 0.1f + 62 * k), 42 * k, IM_COL32(230, 175, 70, 255), -spin);
        CenteredText(dl, m_fontTitle, 120.0f * k, screen.y * 0.1f, IM_COL32(245, 190, 80, 255), "GEARPAW");
        CenteredText(dl, m_fontBody, 28.0f * k, screen.y * 0.1f + 135 * k, IM_COL32(255, 240, 215, 235),
                     "From Mossy Hollow to the Old Workshop");
        const int a = int(155 + 100 * std::sin(float(m_world.Time()) * 3.0f));
        CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.76f, IM_COL32(255, 230, 190, a), "Click or press ENTER to begin");
        CenteredText(dl, m_fontSmall, 22.0f * k, screen.y * 0.76f + 52 * k, IM_COL32(230, 225, 215, 220),
                     "A/D move    Space jump    J punch    K shield    E talk    Esc pause    F11 full screen");
        if (m_settings.bestTime > 0.0f)
            CenteredText(dl, m_fontSmall, 24.0f * k, screen.y * 0.76f + 92 * k, IM_COL32(255, 210, 120, 230),
                         std::format("Best  {}   -   most gears  {}", FormatTime(m_settings.bestTime), m_settings.bestGears));
        CenteredText(dl, m_fontSmall, 18.0f * k, screen.y - 34 * k, IM_COL32(200, 190, 175, 200),
                     "Prototype on the Ember engine - placeholder level, enemies and effects");
        ShadowText(dl, m_fontSmall, 16.0f * k, ImVec2(16 * k, screen.y - 30 * k), IM_COL32(200, 190, 175, 170), kBuild);
    }

    void DrawPause(float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(460 * k, 0));
        ImGui::Begin("##pause", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::PushFont(m_fontHeader);
        const char* title = "PAUSED";
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(title).x) * 0.5f);
        ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.3f, 1.0f), "%s", title);
        ImGui::PopFont();
        ImGui::PushFont(m_fontSmall);
        const float bw = 300 * k;
        if (BigButton("Resume", bw)) SetState(State::Playing);
        if (BigButton("Restart", bw)) Restart();
        if (BigButton("Quit to title", bw)) EnterTitle();
        if (BigButton("Quit game", bw)) Quit();
        ImGui::SetNextItemWidth(bw);
        if (ImGui::SliderFloat("Volume", &m_settings.volume, 0.0f, 1.0f, "%.2f")) Audio::SetMasterVolume(m_settings.volume);
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
        ImGui::TextDisabled("%s", kBuild);
        if (ImGui::Checkbox("Full screen", &m_settings.fullscreen)) {
            GetWindow().SetFullscreen(m_settings.fullscreen);
            SaveSettings();
        }
        ImGui::PopFont();
        ImGui::End();
    }

    void DrawEnd(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        dl->AddRectFilled(ImVec2(0, screen.y * 0.18f), ImVec2(screen.x, screen.y * 0.66f), IM_COL32(25, 15, 5, 180));
        CenteredText(dl, m_fontHeader, 72.0f * k, screen.y * 0.22f, IM_COL32(245, 190, 80, 255), "THE WORKSHOP IS OPEN");
        CenteredText(dl, m_fontBody, 32.0f * k, screen.y * 0.36f, IM_COL32(255, 240, 220, 255),
                     std::format("Time {}    Gears {} / {}    Scrapped {}", FormatTime(m_finalTime), m_gears, m_gearTotal, m_scrapped));
        const int a = int(155 + 100 * std::sin(float(m_world.Time()) * 3.0f));
        CenteredText(dl, m_fontBody, 30.0f * k, screen.y * 0.52f, IM_COL32(255, 230, 190, a), "ENTER to play again   -   Esc for the title");
    }

private:
    struct GroundTop {
        float x0, x1, top;
    };

    World m_world;
    State m_state = State::Title;
    Entity m_player, m_heroPivot, m_hero, m_fist, m_shield, m_sparks, m_dust, m_camera, m_titleCam;
    std::shared_ptr<Mesh> m_cube, m_ball;
    MaterialRef m_grass, m_earth, m_stone, m_mossStone, m_wood, m_bark, m_leaves, m_roof, m_plaster, m_plasterBlue, m_iron, m_rust,
        m_brass, m_brassGlow, m_redGlow, m_windowGlow, m_lampOn, m_lampOff, m_shieldMat, m_hill, m_farHill, m_crate, m_boltMat;
    std::vector<GroundTop> m_groundTops;
    std::vector<Npc> m_npcs;

    // Hero
    float m_vx = 0.0f, m_facing = 1.0f, m_yaw = kHeroTurn, m_coyote = 0.0f, m_jumpBuffer = 0.0f, m_airTime = 0.0f;
    float m_squash = 0.0f, m_runPhase = 0.0f, m_shieldOut = 0.0f, m_dustTimer = 0.0f;
    bool m_shielding = false, m_wasGrounded = true;
    std::vector<entt::entity> m_punchHit;
    int m_hearts = kMaxHearts, m_gears = 0, m_gearTotal = 0, m_scrapped = 0, m_falls = 0;
    float m_invuln = 0.0f, m_elapsed = 0.0f, m_finalTime = 0.0f, m_endTimer = -1.0f;
    glm::vec3 m_checkpoint{0.0f};

    // Camera
    glm::vec3 m_camPos{0.0f};
    float m_camTalkDrop = 0.0f, m_camLead = 2.0f, m_camGroundY = 0.0f, m_camDist = 8.8f, m_titleX = -8.0f;

    // Villagers
    int m_nearNpc = -1, m_talkNpc = -1, m_talkLine = 0;
    float m_talkChars = 0.0f;
    std::array<bool, 3> m_talked{};
    bool m_tonicGiven = false;

    // UI
    std::string m_message;
    float m_messageTimer = 0.0f, m_flash = 0.0f;

    // Testing
    bool m_skipTitle = false, m_playtest = false, m_noRender = false;
    float m_startX = 0.0f;
    int m_previewTalk = -1;
    std::string m_previewPose, m_previewClip;
    float m_previewYaw = 90.0f;
    int m_shotEvery = 0, m_frameNo = 0, m_shotIndex = 0;
    bool m_animated = false, m_wasHeld = false, m_jumpStarted = false;
    enum class Action { None, Attack, Jump, Hang } m_action = Action::None;
    enum class SlamState { None, Falling, Landing } m_slamState = SlamState::None;
    enum class Hang { None, Hanging, Climbing } m_hang = Hang::None;
    LedgeEdge m_hangLedge{};
    float m_hangTime = 0.0f, m_regrab = 0.0f;
    bool m_hangStarted = false, m_climbStarted = false;
    const AttackMove* m_currentMove = nullptr;
    int m_comboStep = -1, m_lastStep = -1;
    float m_attackTime = 0.0f, m_comboRest = 0.0f, m_comboWindowLeft = 0.0f, m_comboTextTimer = 0.0f;
    bool m_comboQueued = false, m_stepHit = false, m_attackStarted = false;
    std::string m_comboText;
    float m_hitStop = 0.0f, m_shake = 0.0f;
    float m_actionLeft = 0.0f;
    float m_heroScale = kHeroHeight;
    float m_shotAt = 0.0f, m_shotClock = 0.0f;
    bool m_shotTaken = false, m_takeShot = false;
    std::string m_shotPath;
};

// ==========================================================================================
int main(int argc, char** argv) {
    try {
        SetLogFile((UserDir() / "gearpaw.log").string()); // for bug reports
        ApplicationDesc desc;
        desc.window.title = "Gearpaw";
        desc.window.width = 1280;
        desc.window.height = 720;
        Gearpaw game(desc, argc, argv);
        return game.Run();
    } catch (const std::exception& e) {
        EMBER_ERROR("Fatal: {}", e.what());
        return 1;
    }
}
