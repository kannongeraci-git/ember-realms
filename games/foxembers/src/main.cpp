// Fox & Embers - a small game made with the Ember engine (milestone 10).
//
// It's night in the old ruins and the fox's tail-flame is fading. Gather the 24 embers scattered
// across the island (each one feeds the flame), then bring them to the shrine to light it.
//
//   Plaza   - the shrine, and embers lying around it
//   West    - stepping stones over the void to a small islet
//   North-W - a high ledge: push a crate against it and climb
//   North-E - a tower with a lift, and a bridge to a lonely pillar
//   East    - a walled courtyard patrolled by two wardens (touching one costs time)
//
// Controls: mouse looks, WASD / arrows move, Shift runs, Space jumps, Esc pauses, F11 full screen.
//
// Command line (testing): --start (skip the title), --playtest (a bot plays the whole game),
//   --fixed-step, --no-render, --frames N, --screenshot file.ppm, --shot-at SECONDS

#include <ember/Ember.h>

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>
#include <nlohmann/json.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace ember;
using json = nlohmann::json;

namespace {

constexpr int kEmberTotal = 24;
constexpr float kTorchMax = 60.0f;      // seconds of flame when full
constexpr float kEmberRefill = 12.0f;   // seconds each ember adds
constexpr float kPenalty = 10.0f;       // falling off, or touching a warden
constexpr float kLowTorch = 20.0f;      // warnings start below this
constexpr glm::vec3 kSpawn{0.0f, 0.0f, 19.0f};
constexpr glm::vec3 kShrine{0.0f, 0.0f, 8.0f};

// Game-side components (plain data)
struct EmberComponent {
    glm::vec3 base{0.0f};
    float phase = 0.0f;
};
struct WardenComponent {
    int id = 0; // (EnTT skips storage for empty structs; give it a field)
};
struct TimedDestroy {
    float seconds = 1.0f;
};

glm::quat Yaw(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0, 1, 0)); }

std::string FormatTime(float seconds) {
    const int s = int(seconds);
    return std::format("{}:{:02}.{}", s / 60, s % 60, int((seconds - float(s)) * 10.0f));
}

// Where saves and the log live: the per-user folder SDL picks (e.g. %APPDATA%\Ember\FoxEmbers on Windows).
std::filesystem::path UserDir() {
    static std::filesystem::path dir = [] {
        char* p = SDL_GetPrefPath("Ember", "FoxEmbers");
        std::filesystem::path d = p ? std::filesystem::path(p) : fs::ExecutableDir();
        SDL_free(p);
        return d;
    }();
    return dir;
}

} // namespace

// ==========================================================================================
class FoxEmbers final : public Application {
public:
    FoxEmbers(ApplicationDesc desc, int argc, char** argv) : Application(std::move(desc), argc, argv) {
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--start") == 0) m_skipTitle = true;
            if (std::strcmp(argv[i], "--playtest") == 0) m_playtest = m_skipTitle = true;
            if (std::strcmp(argv[i], "--ledge-test") == 0) m_ledgeTest = m_playtest = m_skipTitle = true; // no crates: can it climb?
            if (std::strcmp(argv[i], "--no-render") == 0) m_noRender = true;
            if (std::strcmp(argv[i], "--profile") == 0) m_profile = true; // log a CPU profile every 5 seconds
            if (i + 1 < argc && std::strcmp(argv[i], "--shot-at") == 0) m_shotAt = float(std::atof(argv[i + 1]));
            if (i + 1 < argc && std::strcmp(argv[i], "--shot") == 0) m_shotPath = argv[i + 1];
            if (i + 1 < argc && std::strcmp(argv[i], "--preview") == 0) m_preview = argv[i + 1], m_skipTitle = true; // win|lose|pause
        }
    }

protected:
    enum class State { Title, Playing, Paused, Won, Lost };

    // --------------------------------------------------------------------------------------
    void OnInit() override {
        SetQuitOnEscape(false);
        LoadSettings();
        Audio::SetMasterVolume(m_settings.volume);
        if (m_settings.fullscreen) GetWindow().SetFullscreen(true);
        InitUi();
        GetWindow().SetIcon("assets/icon.png");
        Renderer::SetShadowMapSize(2048); // plenty for this small island, and kinder to laptop GPUs

        m_world.AddSystem(SystemPhase::Update, "Embers", [this](World& w, float) {
            const float t = float(w.Time());
            for (auto [e, tr, em] : w.View<TransformComponent, EmberComponent>().each()) {
                tr.local.position = em.base + glm::vec3(0.0f, 0.18f * std::sin(t * 2.2f + em.phase), 0.0f);
                tr.local.rotation = Yaw(t * 90.0f + em.phase * 57.0f);
            }
        });
        m_world.AddSystem(SystemPhase::LateUpdate, "TimedDestroy", [](World& w, float dt) {
            for (auto [e, td] : w.View<TimedDestroy>().each())
                if ((td.seconds -= dt) <= 0.0f) w.DestroyEntity(Entity(e, &w));
        });

        BuildLevel();
        if (m_skipTitle) StartGame();
        else EnterTitle();
        if (m_preview == "win") m_collected = kEmberTotal, m_elapsed = m_finalTime = 214.3f, m_newBest = true, SetState(State::Won);
        if (m_preview == "lose") m_collected = 17, m_torch = 0.0f, SetState(State::Lost);
        if (m_preview == "pause") m_collected = 9, m_torch = 14.0f, m_elapsed = 83.0f, SetState(State::Paused);
    }

    void OnShutdown() override {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }

    void OnEvent(const SDL_Event& e) override { ImGui_ImplSDL2_ProcessEvent(&e); }

    void OnFixedUpdate(float dt) override {
        if (m_state != State::Paused) m_world.FixedUpdate(dt);
    }

    void OnUpdate(float dt) override {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ImGui::GetIO().FontGlobalScale = std::clamp(float(GetWindow().Height()) / 900.0f, 0.7f, 1.6f);

        if (Input::WasKeyPressed(SDL_SCANCODE_F2)) { // performance report in the log (for bug reports)
            const auto& r = Renderer::Stats();
            EMBER_INFO("{:.0f} FPS | {} entities | {} draw calls, {} skinned, {} particles", Fps(), m_world.EntityCount(), r.drawCalls,
                       r.skinned, r.particles);
            Profiler::Report();
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_F11)) {
            m_settings.fullscreen = !GetWindow().IsFullscreen();
            GetWindow().SetFullscreen(m_settings.fullscreen);
            SaveSettings();
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE)) {
            if (m_state == State::Playing) SetState(State::Paused);
            else if (m_state == State::Paused) SetState(State::Playing);
            else if (m_state == State::Won || m_state == State::Lost) EnterTitle();
            else if (m_state == State::Title) Quit();
        }

        m_messageTimer = std::max(0.0f, m_messageTimer - dt);
        m_flash = std::max(0.0f, m_flash - dt * 2.0f);

        switch (m_state) {
            case State::Title: UpdateTitle(dt); break;
            case State::Playing: UpdatePlaying(dt); break;
            case State::Won:
            case State::Lost:
                if (Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasKeyPressed(SDL_SCANCODE_SPACE)) Restart();
                break;
            case State::Paused: break;
        }
        if (m_state == State::Paused) m_world.RefreshTransforms();
        else m_world.Update(dt);
        FollowTail();

        if (m_shotAt > 0.0f) {
            m_shotClock += dt;
            if (!m_shotTaken && m_shotClock >= m_shotAt) m_shotTaken = m_takeShot = true;
        }
        DrawUi();
        if (m_noRender) ImGui::EndFrame(); // nothing will be drawn this frame
        if (m_profile && (m_profileTimer += dt) >= 5.0f) {
            m_profileTimer = 0.0f;
            const auto& r = Renderer::Stats();
            EMBER_INFO("Profile: {} entities, {} draw calls ({} skinned), {} particles, {} triangles", m_world.EntityCount(),
                       r.drawCalls, r.skinned, r.particles, r.triangles);
            Profiler::Report();
        }
    }

    void OnRender(float) override {
        Renderer::BeginFrame();
        m_world.Render(GetWindow().AspectRatio());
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
    // Level
    // ======================================================================================
    MaterialRef Mat(const char* name, glm::vec4 color, float roughness, float metallic = 0.0f) {
        auto m = Material::CreateLit(name);
        m->Set("u_BaseColor", color);
        m->Set("u_Roughness", roughness);
        m->Set("u_Metallic", metallic);
        return m;
    }

    // A static block: visible box + matching collider. `top` is the height of its upper face.
    Entity Block(const char* name, glm::vec3 center, glm::vec3 size, const MaterialRef& mat, float yaw = 0.0f) {
        Entity e = m_world.CreateEntity(name);
        e.Local().position = center;
        e.Local().scale = size;
        e.Local().rotation = Yaw(yaw);
        e.Add<MeshRendererComponent>(m_cube, mat);
        e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        return e;
    }
    Entity Pillar(glm::vec3 topCenter, float width, float depth = 8.0f) { // rises out of the void
        return Block("Pillar", topCenter - glm::vec3(0.0f, depth * 0.5f, 0.0f), {width, depth, width}, m_stone);
    }

    Entity Brazier(glm::vec3 floor, bool lit, float size = 1.0f, const char* name = "Brazier") {
        Entity b = m_world.CreateEntity(name);
        b.Local().position = floor;
        b.Local().scale = glm::vec3(size);
        Entity pillar = m_world.CreateEntity("Pillar", b);
        pillar.Local().position = {0.0f, 0.45f, 0.0f};
        pillar.Local().scale = {0.4f, 0.9f, 0.4f};
        pillar.Add<MeshRendererComponent>(m_cube, m_stone);
        pillar.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        Entity bowl = m_world.CreateEntity("Bowl", b);
        bowl.Local().position = {0.0f, 0.95f, 0.0f};
        bowl.Local().scale = {0.75f, 0.14f, 0.75f};
        bowl.Add<MeshRendererComponent>(m_cube, m_iron);

        Entity fire = m_world.CreateEntity("Fire", b);
        fire.Local().position = {0.0f, 1.06f, 0.0f};
        auto& fx = fire.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
        fx.sizeStart *= size;
        fx.emitting = lit;
        fire.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.5f, 0.2f}, lit ? 12.0f * size : 0.0f,
                                                7.0f * size, 0.4f});
        Entity sparks = m_world.CreateEntity("Sparks", fire);
        sparks.Add<ParticleEmitterComponent>(ParticlePreset("Sparks")).emitting = lit;
        Entity smoke = m_world.CreateEntity("Smoke", fire);
        smoke.Local().position = {0.0f, 0.5f, 0.0f};
        smoke.Add<ParticleEmitterComponent>(ParticlePreset("Smoke")).emitting = lit;
        if (lit) {
            auto& src = fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.5f, true);
            src.maxDistance = 14.0f;
        }
        return b;
    }

    void Ember(glm::vec3 pos) {
        static int count = 0;
        Entity e = m_world.CreateEntity("Ember");
        e.Local().position = pos;
        e.Local().scale = glm::vec3(0.32f);
        e.Add<MeshRendererComponent>(m_ball, m_emberMat);
        e.Add<EmberComponent>(EmberComponent{pos, float(++count) * 1.7f});
        auto& fx = e.Add<ParticleEmitterComponent>(ParticlePreset("Magic"));
        fx.rate = 14.0f;
        fx.spawnRadius = 0.15f;
        fx.velocity = {0.0f, 0.4f, 0.0f};
        fx.gravity = {0.0f, 0.6f, 0.0f};
        fx.lifetimeMin = 0.5f;
        fx.lifetimeMax = 1.1f;
        fx.sizeStart = 0.05f;
        fx.colorStart = {1.0f, 0.6f, 0.15f, 1.0f};
        fx.colorEnd = {1.0f, 0.2f, 0.05f, 0.0f};
        fx.intensity = 4.0f;
    }

    void Crate(glm::vec3 pos) {
        Entity c = m_world.CreateEntity("Crate");
        c.Local().position = pos;
        c.Add<MeshRendererComponent>(m_cube, m_crateMat);
        c.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box(glm::vec3(0.5f)), 25.0f));
    }

    Entity Warden(glm::vec3 from, glm::vec3 to) {
        auto model = Assets::LoadModel("assets/models/CesiumMan.glb");
        Entity w = m_world.CreateEntity("Warden");
        w.Local().position = from;
        w.Add<WardenComponent>();
        if (model) m_world.Instantiate(*model, "Body", w);
        auto& lua = w.AddScript<LuaScript>("assets/scripts/patrol.lua");
        lua.properties["from_x"] = double(from.x);
        lua.properties["from_z"] = double(from.z);
        lua.properties["to_x"] = double(to.x);
        lua.properties["to_z"] = double(to.z);
        lua.properties["speed"] = 1.5;
        lua.properties["walk_clip"] = model && !model->animations.empty() ? model->animations.front()->name : std::string("Walk");
        // A red, menacing glow so they read as danger from a distance.
        Entity aura = m_world.CreateEntity("Aura", w);
        aura.Local().position = {0.0f, 1.1f, 0.0f};
        auto& fx = aura.Add<ParticleEmitterComponent>(ParticlePreset("Magic"));
        fx.rate = 25.0f;
        fx.spawnRadius = 0.45f;
        fx.colorStart = {1.0f, 0.1f, 0.15f, 1.0f};
        fx.colorEnd = {0.5f, 0.0f, 0.2f, 0.0f};
        fx.intensity = 3.0f;
        return w;
    }

    void BuildLevel() {
        m_world.Clear();
        m_embersLeft = 0;
        m_cube = std::shared_ptr<Mesh>(Mesh::Cube());
        m_ball = std::shared_ptr<Mesh>(Mesh::Sphere(0.5f, 24, 12));
        m_stone = Mat("Stone", {0.42f, 0.42f, 0.46f, 1.0f}, 0.85f);
        m_darkStone = Mat("Rock", {0.2f, 0.19f, 0.21f, 1.0f}, 0.95f);
        m_iron = Mat("Iron", {0.08f, 0.07f, 0.07f, 1.0f}, 0.45f, 0.8f);
        m_emberMat = Mat("Ember", {0.1f, 0.05f, 0.02f, 1.0f}, 0.4f);
        m_emberMat->Set("u_Emissive", glm::vec3(1.0f, 0.32f, 0.04f) * 5.0f);
        m_crateMat = Mat("Crate", {1.0f, 1.0f, 1.0f, 1.0f}, 0.8f);
        m_crateMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));

        // Night: a dim blue moon, dark sky, a little fog. The fires do the rest.
        Environment& env = m_world.environment;
        env = {};
        env.skyZenith = {0.012f, 0.018f, 0.05f};
        env.skyHorizon = {0.05f, 0.065f, 0.12f};
        env.groundColor = {0.02f, 0.02f, 0.025f};
        env.ambientIntensity = 0.55f;
        env.fogDensity = 0.018f;
        env.exposure = 1.5f;
        env.shadowDistance = 40.0f;
        Entity moon = m_world.CreateEntity("Moon");
        moon.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(0.5f, -0.75f, -0.45f)), glm::vec3(0, 1, 0));
        moon.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, {0.55f, 0.65f, 1.0f}, 0.9f});

        // The island: a thick slab of rock with a tiled top.
        auto groundMat = Mat("Ground", {0.55f, 0.6f, 0.5f, 1.0f}, 0.9f);
        groundMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/floor_tiles.png"));
        Entity ground = m_world.CreateEntity("Ground");
        ground.Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Plane(48.0f, 24.0f)), groundMat);
        Entity cliff = m_world.CreateEntity("Cliff");
        cliff.Local().position = {0.0f, -4.02f, 0.0f};
        cliff.Local().scale = {48.0f, 8.0f, 48.0f};
        cliff.Add<MeshRendererComponent>(m_cube, m_darkStone);
        Entity groundBody = m_world.CreateEntity("GroundCollider");
        groundBody.Local().position = {0.0f, -1.0f, 0.0f};
        groundBody.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box({24.0f, 1.0f, 24.0f})));

        // --- Plaza: the shrine, two lit braziers and six easy embers ------------------------
        Block("ShrineBase", kShrine + glm::vec3(0, 0.3f, 0), {3.0f, 0.6f, 3.0f}, m_stone);
        Brazier(kShrine + glm::vec3(0, 0.6f, 0), false, 1.6f, "Shrine");
        for (int i = 0; i < 4; ++i) {
            const float a = glm::radians(45.0f + 90.0f * float(i));
            Block("ShrinePost", kShrine + glm::vec3(std::cos(a) * 2.6f, 0.9f, std::sin(a) * 2.6f), {0.4f, 1.8f, 0.4f}, m_stone);
        }
        Brazier({-5.0f, 0.0f, 14.0f}, true);
        Brazier({5.0f, 0.0f, 14.0f}, true);
        for (glm::vec3 p : {glm::vec3(-3, 0.9f, 11), glm::vec3(3, 0.9f, 11), glm::vec3(-7, 0.9f, 18), glm::vec3(7, 0.9f, 18),
                            glm::vec3(-10, 0.9f, 8), glm::vec3(10, 0.9f, 8)})
            Ember(p);
        // Ruined columns for atmosphere
        for (glm::vec3 p : {glm::vec3(-12, 0, 16), glm::vec3(12, 0, 16), glm::vec3(-14, 0, 2), glm::vec3(-4, 0, -6),
                            glm::vec3(4, 0, -4), glm::vec3(-20, 0, 20)}) {
            const float h = 1.5f + std::fmod(std::abs(p.x * 7.3f + p.z * 3.1f), 2.5f);
            Block("Column", p + glm::vec3(0, h * 0.5f, 0), {0.8f, h, 0.8f}, m_stone, p.x * 10.0f);
        }

        // --- West: stepping stones over the void to an islet -------------------------------
        const glm::vec3 stones[] = {{-27.0f, 0.2f, 4.0f}, {-30.0f, 0.6f, 5.5f}, {-33.0f, 1.0f, 4.0f}, {-36.0f, 1.2f, 6.0f},
                                    {-39.0f, 1.2f, 4.5f}};
        for (const glm::vec3& s : stones) Pillar(s, 1.8f);
        Ember(stones[1] + glm::vec3(0, 0.9f, 0));
        Ember(stones[3] + glm::vec3(0, 0.9f, 0));
        Block("Islet", {-45.0f, 1.5f - 4.0f, 5.0f}, {7.0f, 8.0f, 7.0f}, m_darkStone);
        Brazier({-47.5f, 1.5f, 7.5f}, true);
        for (glm::vec3 p : {glm::vec3(-46, 2.4f, 3), glm::vec3(-43.5f, 2.4f, 7), glm::vec3(-44.5f, 2.4f, 4.5f)}) Ember(p);

        // --- North-west: the high ledge (push a crate against it to climb) -----------------
        // 2.4 m: too high to jump onto from the ground (1.8 m jump + 0.4 m step-up), easy from a 1 m crate.
        Block("Ledge", {-14.0f, 1.2f, -14.0f}, {8.0f, 2.4f, 6.0f}, m_stone);
        Brazier({-17.0f, 2.4f, -16.0f}, true);
        for (glm::vec3 p : {glm::vec3(-16.5f, 3.3f, -13), glm::vec3(-14, 3.3f, -12.5f), glm::vec3(-11.5f, 3.3f, -15),
                            glm::vec3(-14, 3.3f, -16)})
            Ember(p);
        Crate({-12.0f, 0.5f, -7.5f});
        Crate({-15.5f, 0.5f, -7.0f});
        Crate({-9.0f, 0.5f, -9.5f});

        // --- North-east: tower, lift and bridge ---------------------------------------------
        Block("Tower", {12.0f, 2.5f, -16.0f}, {6.0f, 5.0f, 6.0f}, m_stone);
        Entity lift = m_world.CreateEntity("Lift");
        lift.Local().position = {12.0f, 0.15f, -11.5f};
        lift.Local().scale = {2.6f, 0.3f, 2.6f};
        lift.Add<MeshRendererComponent>(m_cube, m_iron);
        lift.Add<RigidBodyComponent>(RigidBodyComponent::Kinematic(Collider::Box(glm::vec3(0.5f))));
        lift.AddScript<LuaScript>("assets/scripts/lift.lua").properties = {{"bottom", 0.15}, {"top", 4.85}, {"period", 10.0}};
        Brazier({14.2f, 5.0f, -18.2f}, true);
        Block("Bridge", {18.5f, 4.9f, -16.0f}, {7.0f, 0.2f, 1.4f}, m_iron);
        Pillar({23.0f, 5.0f, -16.0f}, 2.4f, 5.0f);
        for (glm::vec3 p : {glm::vec3(12, 5.9f, -17), glm::vec3(10, 5.9f, -14.5f), glm::vec3(18.5f, 5.9f, -16),
                            glm::vec3(23, 5.9f, -16)})
            Ember(p);

        // --- East: the warden courtyard ---------------------------------------------------
        const float wallH = 2.2f;
        auto wall = [&](glm::vec3 a, glm::vec3 b) { // axis-aligned segment from a to b (on the ground)
            const glm::vec3 c = (a + b) * 0.5f;
            const glm::vec3 d = glm::abs(b - a);
            Block("Wall", {c.x, wallH * 0.5f, c.z}, {std::max(d.x, 0.6f), wallH, std::max(d.z, 0.6f)}, m_stone);
        };
        wall({11, 0, -2}, {11, 0, 2.5f});
        wall({11, 0, 5.5f}, {11, 0, 10});
        wall({22, 0, -2}, {22, 0, 10});
        wall({11, 0, -2}, {15.5f, 0, -2});
        wall({17.5f, 0, -2}, {22, 0, -2});
        wall({11, 0, 10}, {22, 0, 10});
        Brazier({21.0f, 0.0f, 4.0f}, true);
        Warden({13.0f, 0.0f, 1.5f}, {20.0f, 0.0f, 1.5f});
        Warden({20.0f, 0.0f, 7.0f}, {13.0f, 0.0f, 7.0f});
        for (glm::vec3 p : {glm::vec3(13, 0.9f, -0.8f), glm::vec3(20.5f, 0.9f, -0.8f), glm::vec3(16.5f, 0.9f, 4),
                            glm::vec3(13, 0.9f, 8.8f), glm::vec3(20.5f, 0.9f, 8.8f)})
            Ember(p);

        m_embersLeft = int(m_world.View<EmberComponent>().size());
        if (m_embersLeft != kEmberTotal) EMBER_WARN("Level has {} embers (expected {})", m_embersLeft, kEmberTotal);

        // --- The fox ---------------------------------------------------------------------
        SpawnFox();

        // A camera that slowly circles the island behind the title screen.
        m_titleCam = m_world.CreateEntity("TitleCamera");
        m_titleCam.Add<CameraComponent>().primary = false;

        // Night sounds and music (2D loops)
        Entity ambience = m_world.CreateEntity("Ambience");
        auto& night = ambience.Add<AudioSourceComponent>("assets/audio/night_loop.wav", 0.45f, true);
        night.spatial = false;
        Entity music = m_world.CreateEntity("Music");
        auto& mus = music.Add<AudioSourceComponent>("assets/audio/music_loop.wav", m_settings.music ? 0.32f : 0.0f, true);
        mus.spatial = false;

        m_world.RefreshTransforms();
    }

    void SpawnFox() {
        m_player = m_world.CreateEntity("Player");
        m_player.Local().position = kSpawn;
        auto& cc = m_player.Add<CharacterControllerComponent>();
        cc.height = 1.2f;
        cc.radius = 0.35f;
        cc.jumpSpeed = 6.0f;
        auto& move = m_player.AddScript<CharacterMovement>();
        move.walkSpeed = 2.4f;
        move.runSpeed = 6.5f;
        move.arrowKeys = true;
        move.inputEnabled = false;

        if (auto model = Assets::LoadModel("assets/models/Fox.glb")) {
            m_fox = m_world.Instantiate(*model, "FoxModel", m_player);
            m_fox.Local().scale = glm::vec3(0.01f);
            m_fox.Local().rotation = Yaw(180.0f);
            auto& anim = m_fox.Get<AnimatorComponent>();
            anim.clip = "Survey";
            anim.blendSpace = {{"Survey", 0.0f}, {"Walk", 1.6f}, {"Run", 6.0f}};
            m_tailTip = m_fox.FindChild("b_Tail03_014");
        }
        // The fox's tail-flame (its life) and the light it casts. Positioned on the tail tip every frame.
        m_flame = m_world.CreateEntity("TailFlame");
        auto& fx = m_flame.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
        fx.sizeStart = 0.1f;
        fx.spawnRadius = 0.04f;
        fx.rate = 40.0f;
        fx.intensity = 1.6f;
        fx.lifetimeMin = 0.3f;
        fx.lifetimeMax = 0.6f;
        m_flame.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.55f, 0.25f}, 6.0f, 6.0f, 0.3f});
        m_dust = m_world.CreateEntity("FootDust", m_player);
        m_dust.Add<ParticleEmitterComponent>(ParticlePreset("Dust"));

        Entity cam = m_world.CreateEntity("Camera");
        cam.Add<CameraComponent>().primary = false;
        auto& tp = cam.AddScript<ThirdPersonCamera>(m_player);
        tp.targetOffset = {0.0f, 0.8f, 0.0f};
        tp.distance = 5.0f;
        tp.pitch = 18.0f;
        tp.yaw = 0.0f;
        tp.alwaysLook = true;
        tp.inputEnabled = false;
        tp.lookSensitivity = 0.15f * m_settings.sensitivity;
        tp.invertY = m_settings.invertY;
        m_camera = cam;
    }

    // ======================================================================================
    // States
    // ======================================================================================
    template <typename F> void ForScripts(F&& f) {
        if (m_player.Valid())
            for (auto& s : m_player.Get<ScriptComponent>().scripts)
                if (auto* m = dynamic_cast<CharacterMovement*>(s.get())) f(*m);
    }
    ThirdPersonCamera* CameraScript() {
        if (!m_camera.Valid()) return nullptr;
        for (auto& s : m_camera.Get<ScriptComponent>().scripts)
            if (auto* c = dynamic_cast<ThirdPersonCamera*>(s.get())) return c;
        return nullptr;
    }

    void SetState(State s) {
        m_state = s;
        const bool playing = s == State::Playing;
        ForScripts([&](CharacterMovement& m) { m.inputEnabled = playing && !m_playtest; });
        if (auto* tp = CameraScript()) {
            tp->inputEnabled = playing && !m_playtest;
            tp->lookSensitivity = 0.15f * m_settings.sensitivity;
            tp->invertY = m_settings.invertY;
        }
        if (!playing || m_playtest) Input::SetRelativeMouse(false);
        const bool title = s == State::Title;
        if (m_titleCam.Valid()) m_titleCam.Get<CameraComponent>().primary = title;
        if (m_camera.Valid()) m_camera.Get<CameraComponent>().primary = !title;
    }

    void EnterTitle() {
        if (m_state != State::Title) {
            BuildLevel();
        }
        m_titleAngle = 0.0f;
        SetState(State::Title);
    }

    void StartGame() {
        m_torch = kTorchMax;
        m_elapsed = 0.0f;
        m_collected = 0;
        m_shrineLit = false;
        m_endTimer = 0.0f;
        m_hurtCooldown = 0.0f;
        m_checkpoint = kSpawn;
        m_newBest = false;
        Message("Gather the embers before your flame goes out!", 4.0f);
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
        m_titleAngle += dt * 0.08f;
        const glm::vec3 eye{std::cos(m_titleAngle) * 34.0f, 16.0f, std::sin(m_titleAngle) * 34.0f};
        m_titleCam.Local().position = eye;
        m_titleCam.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(0, 1.5f, 0) - eye), glm::vec3(0, 1, 0));
        if (Input::WasKeyPressed(SDL_SCANCODE_RETURN) || Input::WasKeyPressed(SDL_SCANCODE_SPACE) ||
            Input::WasMousePressed(MouseButton::Left))
            StartGame();
    }

    void UpdatePlaying(float dt) {
        m_elapsed += dt;
        m_hurtCooldown = std::max(0.0f, m_hurtCooldown - dt);
        if (m_ledgeTest) {
            RunLedgeTest();
            return;
        }
        if (m_playtest) RunPlaytest(dt);

        const auto& cc = m_player.Get<CharacterControllerComponent>();
        const glm::vec3 pos = m_player.Local().position;

        // The flame burns down. Warn when it gets low.
        if (!m_shrineLit) {
            m_torch -= dt;
            if (m_torch < kLowTorch) {
                m_lowTick -= dt;
                if (m_lowTick <= 0.0f) {
                    Audio::Play("assets/audio/low_torch.wav", 0.6f);
                    m_lowTick = m_torch < 10.0f ? 0.6f : 1.2f;
                }
            }
            if (m_torch <= 0.0f) {
                m_torch = 0.0f;
                Lose();
                return;
            }
        }

        // Safe ground for respawning: remember where we last stood (not on the lift).
        m_checkpointTimer -= dt;
        if (cc.onGround && m_checkpointTimer <= 0.0f) {
            Entity lift = m_world.Find("Lift");
            const bool onLift = lift && glm::length(glm::vec2(pos.x - lift.Local().position.x, pos.z - lift.Local().position.z)) < 1.8f;
            if (!onLift) m_checkpoint = pos;
            m_checkpointTimer = 0.5f;
        }
        if (pos.y < -6.0f) {
            Audio::Play("assets/audio/fall.wav", 0.8f);
            m_torch -= kPenalty;
            m_flash = 1.0f;
            Message(std::format("You fell!  -{:.0f}s", kPenalty));
            EMBER_INFO("Fell off at ({:.1f}, {:.1f}): -{:.0f}s", pos.x, pos.z, kPenalty);
            m_world.GetPhysics().Teleport(m_player, m_checkpoint + glm::vec3(0, 0.2f, 0), m_player.Local().rotation);
        }

        // Embers
        const glm::vec3 chest = pos + glm::vec3(0, 0.5f, 0);
        for (auto [e, t, em] : m_world.View<TransformComponent, EmberComponent>().each()) {
            if (glm::length(t.local.position - chest) > 1.1f) continue;
            Collect(Entity(e, &m_world));
            break; // one per frame keeps the view iteration safe
        }

        // Wardens
        if (m_hurtCooldown <= 0.0f)
            for (auto [e, t, w] : m_world.View<TransformComponent, WardenComponent>().each()) {
                const glm::vec3 d = pos - t.local.position;
                if (glm::length(glm::vec2(d.x, d.z)) < 0.95f && std::abs(d.y) < 1.6f) {
                    Audio::Play("assets/audio/hurt.wav", 0.9f);
                    m_torch -= kPenalty;
                    m_flash = 1.0f;
                    m_hurtCooldown = 1.5f;
                    Message(std::format("A warden! -{:.0f}s", kPenalty));
                    EMBER_INFO("Touched a warden: -{:.0f}s", kPenalty);
                    const glm::vec3 away = glm::length(glm::vec2(d.x, d.z)) > 0.01f ? glm::normalize(glm::vec3(d.x, 0, d.z)) : glm::vec3(1, 0, 0);
                    ForScripts([&](CharacterMovement& m) { m.Knockback(away * 9.0f + glm::vec3(0, 1, 0)); });
                    break;
                }
            }

        // Footstep dust while running
        if (m_fox.Valid()) {
            const float phase = m_fox.Get<AnimatorComponent>().Phase();
            const float speed = glm::length(glm::vec2(cc.velocity.x, cc.velocity.z));
            if (((m_lastPhase < 0.5f && phase >= 0.5f) || phase < m_lastPhase) && cc.onGround && speed > 3.5f)
                m_dust.Get<ParticleEmitterComponent>().Burst(6);
            m_lastPhase = phase;
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_SPACE) && cc.onGround && !m_playtest) Audio::Play("assets/audio/jump.wav", 0.35f);

        // The shrine: bring every ember back to light it.
        if (m_collected == kEmberTotal && !m_shrineLit && glm::length(glm::vec2(pos.x - kShrine.x, pos.z - kShrine.z)) < 3.2f)
            LightShrine();
        if (m_shrineLit) {
            m_endTimer += dt;
            if (m_endTimer > 2.8f) Win();
        }
    }

    void Collect(Entity ember) {
        const glm::vec3 p = ember.Local().position;
        m_world.DestroyEntity(ember);
        ++m_collected;
        m_torch = std::min(kTorchMax, m_torch + kEmberRefill);
        m_checkpoint = m_player.Local().position;
        Audio::Play("assets/audio/pickup.wav", 0.8f, 1.0f + 0.02f * float(m_collected));
        // A one-off burst where it was
        Entity burst = m_world.CreateEntity("EmberBurst");
        burst.Local().position = p;
        auto& fx = burst.Add<ParticleEmitterComponent>(ParticlePreset("Sparks"));
        fx.emitting = false;
        fx.burstOnStart = 40;
        fx.velocity = {0.0f, 2.5f, 0.0f};
        fx.spread = 0.9f;
        burst.Add<TimedDestroy>(TimedDestroy{1.6f});
        if (m_collected == kEmberTotal) Message("Every ember! Carry them to the shrine.", 5.0f);
        else Message(std::format("+{:.0f}s", kEmberRefill), 1.2f);
    }

    void LightShrine() {
        m_shrineLit = true;
        m_endTimer = 0.0f;
        Audio::Play("assets/audio/ignite.wav", 1.0f);
        if (Entity shrine = m_world.Find("Shrine"))
            if (Entity fire = shrine.FindChild("Fire")) {
                fire.Get<ParticleEmitterComponent>().emitting = true;
                fire.Get<LightComponent>().intensity = 40.0f;
                fire.Get<LightComponent>().range = 18.0f;
                for (Entity c : fire.Children())
                    if (auto* fx = c.TryGet<ParticleEmitterComponent>()) fx->emitting = true;
                auto& burst = fire.Get<ParticleEmitterComponent>();
                burst.Burst(150);
                auto& src = fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.8f, true);
                src.maxDistance = 25.0f;
            }
        Message("The shrine burns bright!", 4.0f);
    }

    void Win() {
        m_finalTime = m_elapsed;
        if (m_settings.bestTime <= 0.0f || m_finalTime < m_settings.bestTime) {
            m_settings.bestTime = m_finalTime;
            m_newBest = true;
        }
        ++m_settings.wins;
        SaveSettings();
        Audio::Play("assets/audio/win.wav", 0.9f);
        EMBER_INFO("WIN: all {} embers, shrine lit in {} (torch left {:.1f}s){}", kEmberTotal, FormatTime(m_finalTime), m_torch,
                   m_newBest ? " - new best!" : "");
        SetState(State::Won);
        if (m_playtest) Quit();
    }

    void Lose() {
        Audio::Play("assets/audio/lose.wav", 0.9f);
        EMBER_INFO("LOSE: the flame went out with {} / {} embers after {}", m_collected, kEmberTotal, FormatTime(m_elapsed));
        SetState(State::Lost);
        if (m_playtest) Quit();
    }

    // The tail-flame follows the tip of the fox's tail, and burns as brightly as there is time left.
    void FollowTail() {
        if (!m_flame.Valid()) return;
        glm::vec3 p = m_player.Valid() ? m_player.Local().position + glm::vec3(0, 0.6f, 0) : glm::vec3(0.0f);
        if (m_tailTip.Valid()) p = glm::vec3(m_tailTip.Get<TransformComponent>().world[3]);
        m_flame.Local().position = p;
        const float life = m_state == State::Title ? 1.0f : std::clamp(m_torch / kTorchMax, 0.0f, 1.0f);
        auto& fx = m_flame.Get<ParticleEmitterComponent>();
        fx.rate = 12.0f + 30.0f * life;
        fx.sizeStart = 0.04f + 0.07f * life;
        fx.emitting = m_state != State::Lost;
        m_flame.Get<LightComponent>().intensity = (m_state == State::Lost) ? 0.0f : 1.5f + 7.0f * life;
    }

    // ======================================================================================
    // Automated playtest: a bot walks the whole route (all 24 embers, then the shrine).
    // It uses the same movement as a player (an "autopilot" direction, run and jump), so it
    // proves the level can be finished and the game logic works end to end.
    // ======================================================================================
    struct Step {
        enum Kind { Go, Jump, WaitLift, Push } kind = Go;
        glm::vec3 target{0.0f};
        bool run = true;
    };
    std::vector<Step> m_route;
    std::size_t m_step = 0;
    float m_stepTime = 0.0f;

    void BuildRoute() {
        auto go = [&](float x, float z, bool run = true) { m_route.push_back({Step::Go, {x, 0, z}, run}); };
        auto jump = [&](float x, float z) { m_route.push_back({Step::Jump, {x, 0, z}, true}); };
        // Plaza
        go(-3, 11); go(-7, 18); go(3, 11); go(7, 18); go(10, 8); go(0, 5); go(-10, 8);
        // West: stones and islet
        go(-23.5f, 4.2f); jump(-27, 4); jump(-30, 5.5f); jump(-33, 4); jump(-36, 6); jump(-39, 4.5f); jump(-43.0f, 4.8f);
        go(-44.5f, 4.5f); go(-46, 3); go(-43.5f, 7);
        jump(-39, 4.5f); jump(-36, 6); jump(-33, 4); jump(-30, 5.5f); jump(-27, 4); jump(-22.5f, 4.0f);
        // North-west: push the middle crate north against the ledge, climb
        go(-12, -5.5f); m_route.push_back({Step::Push, {-12, 0, -10.4f}, false});
        go(-12, -8.6f, false); jump(-12, -10.4f); jump(-12.2f, -12.4f);
        go(-14, -12.5f); go(-16.5f, -13); go(-14, -16); go(-11.5f, -15);
        go(-12.5f, -11.6f); go(-8, -8);
        // North-east: lift up, tower, bridge, pillar
        go(12, -8.5f); m_route.push_back({Step::WaitLift, {12, 0, -11.5f}, false});
        go(12, -14.0f, false); go(10, -14.5f); go(12, -17);
        go(15.2f, -16); go(18.5f, -16, false); go(22.6f, -16, false);
        go(18.5f, -16, false); go(15.5f, -16); go(12, -13.3f, false);
        m_route.push_back({Step::WaitLift, {12, 0, -11.5f}, false}); // ride it down (it's waiting at the top)
        go(12, -8);
        // East: the courtyard (enter through the west gap, dodge as best a bot can)
        go(8, 4); go(12.5f, 4); go(13, -0.8f); go(16.5f, 4); go(20.5f, -0.8f); go(20.5f, 8.8f); go(16.5f, 8.5f); go(13, 8.8f);
        go(12.5f, 4); go(8, 4);
        // Shrine
        go(0, 10.5f);
    }

    // Negative test: with every crate gone, jumping at the ledge must never get the fox on top.
    void RunLedgeTest() {
        if (!m_ledgeStarted) {
            m_ledgeStarted = true;
            for (auto [e, n] : m_world.View<NameComponent>().each())
                if (n.name == "Crate") m_world.DestroyEntity(Entity(e, &m_world));
            m_world.GetPhysics().Teleport(m_player, {-14.0f, 0.05f, -9.6f}, m_player.Local().rotation);
        }
        ForScripts([&](CharacterMovement& m) {
            m.autopilot = {0.0f, 0.0f, -1.0f};
            m.autopilotRun = true;
        });
        auto& cc = m_player.Get<CharacterControllerComponent>();
        if (cc.onGround) cc.jump = true;
        m_ledgeMaxY = std::max(m_ledgeMaxY, m_player.Local().position.y);
        if (m_elapsed > 8.0f) {
            EMBER_INFO("Ledge test: highest point {:.2f} m (ledge top 2.4) -> {}", m_ledgeMaxY,
                       m_ledgeMaxY < 2.3f ? "unreachable without a crate (PASS)" : "climbable without a crate (FAIL)");
            Quit();
        }
    }

    void RunPlaytest(float dt) {
        if (m_route.empty()) BuildRoute();
        CharacterMovement* move = nullptr;
        ForScripts([&](CharacterMovement& m) { move = &m; });
        if (!move) return;
        auto& cc = m_player.Get<CharacterControllerComponent>();
        const glm::vec3 pos = m_player.Local().position;
        m_stepTime += dt;
        m_logTimer += dt;
        if (m_logTimer > 5.0f) {
            m_logTimer = 0.0f;
            EMBER_INFO("Playtest t={:.0f}s step {}/{}: fox at ({:.1f}, {:.1f}, {:.1f}), {} embers, flame {:.0f}s",
                       m_elapsed, m_step, m_route.size(), pos.x, pos.y, pos.z, m_collected, m_torch);
        }
        if (m_step >= m_route.size()) {
            move->autopilot = glm::vec3(0.0f);
            return;
        }
        const Step& s = m_route[m_step];
        glm::vec3 to = s.target - pos;
        to.y = 0.0f;
        const float dist = glm::length(to);
        auto next = [&] {
            ++m_step;
            m_stepTime = 0.0f;
            m_jumped = false;
        };
        if (m_stepTime > 25.0f) {
            EMBER_WARN("Playtest: stuck on step {} (target {:.1f}, {:.1f}) at ({:.1f}, {:.1f}, {:.1f})", m_step, s.target.x,
                       s.target.z, pos.x, pos.y, pos.z);
            next();
            return;
        }
        switch (s.kind) {
            case Step::Go:
            case Step::Push:
                move->autopilot = dist > 0.01f ? to / dist : glm::vec3(0.0f);
                move->autopilotRun = s.run && dist > 1.5f;
                if (dist < (s.kind == Step::Push ? 0.9f : 0.45f)) next();
                if (s.kind == Step::Push) { // done when the crate in front reaches the ledge
                    for (auto [e, n, t] : m_world.View<NameComponent, TransformComponent>().each())
                        if (n.name == "Crate" && std::abs(t.local.position.x - s.target.x) < 1.2f && t.local.position.z < -10.2f) {
                            next();
                            break;
                        }
                }
                break;
            case Step::Jump:
                move->autopilot = dist > 0.01f ? to / dist : glm::vec3(0.0f);
                move->autopilotRun = true;
                if (!m_jumped && cc.onGround && m_stepTime > 0.1f) {
                    cc.jump = true;
                    m_jumped = true;
                } else if (m_jumped && cc.onGround && m_stepTime > 0.4f) {
                    if (dist < 0.9f) next();
                    else m_jumped = false; // landed short: hop again
                }
                break;
            case Step::WaitLift: {
                Entity lift = m_world.Find("Lift");
                if (!lift) { next(); break; }
                const float liftY = lift.Local().position.y;
                const bool onLift = dist < 0.6f && std::abs(pos.y - (liftY + 0.15f)) < 0.4f;
                if (!onLift) {
                    // Board when the lift is near the level we're at.
                    const bool liftHere = std::abs((liftY + 0.15f) - pos.y) < 0.4f;
                    move->autopilot = liftHere && dist > 0.01f ? to / dist : glm::vec3(0.0f);
                    move->autopilotRun = false;
                } else {
                    move->autopilot = glm::vec3(0.0f);
                    // Ride until it reaches the other end.
                    const bool atTop = liftY > 4.7f, atBottom = liftY < 0.3f;
                    if (!m_rideStart) m_rideStart = liftY;
                    if ((*m_rideStart < 2.5f && atTop) || (*m_rideStart >= 2.5f && atBottom)) {
                        m_rideStart.reset();
                        next();
                    }
                }
                break;
            }
        }
    }

    // ======================================================================================
    // Settings + best time (saved in the per-user folder)
    // ======================================================================================
    struct Settings {
        float volume = 0.8f;
        float sensitivity = 1.0f;
        bool invertY = false;
        bool music = true;
        bool fullscreen = false;
        float bestTime = 0.0f;
        int wins = 0;
    } m_settings;

    void LoadSettings() {
        std::ifstream in(UserDir() / "save.json");
        if (!in) return;
        try {
            const json j = json::parse(in);
            m_settings.volume = j.value("volume", m_settings.volume);
            m_settings.sensitivity = j.value("sensitivity", m_settings.sensitivity);
            m_settings.invertY = j.value("invertY", m_settings.invertY);
            m_settings.music = j.value("music", m_settings.music);
            m_settings.fullscreen = j.value("fullscreen", m_settings.fullscreen);
            m_settings.bestTime = j.value("bestTime", m_settings.bestTime);
            m_settings.wins = j.value("wins", m_settings.wins);
        } catch (const std::exception& e) {
            EMBER_WARN("Ignoring a damaged save file: {}", e.what());
        }
    }
    void SaveSettings() {
        if (m_playtest) return; // a bot's time is not a record
        std::ofstream out(UserDir() / "save.json");
        out << json{{"volume", m_settings.volume}, {"sensitivity", m_settings.sensitivity}, {"invertY", m_settings.invertY},
                    {"music", m_settings.music},   {"fullscreen", m_settings.fullscreen},   {"bestTime", m_settings.bestTime},
                    {"wins", m_settings.wins}}
                   .dump(2);
    }

    // ======================================================================================
    // UI (Dear ImGui): HUD, title, pause, win and lose screens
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
        io.IniFilename = nullptr; // no imgui.ini next to the game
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
        m_fontTitle = add(m_titleTtf, 110.0f);

        ImGuiStyle& s = ImGui::GetStyle();
        ImGui::StyleColorsDark();
        s.WindowRounding = 14.0f;
        s.FrameRounding = 10.0f;
        s.GrabRounding = 10.0f;
        s.WindowPadding = ImVec2(28, 24);
        s.FramePadding = ImVec2(14, 8);
        s.ItemSpacing = ImVec2(12, 12);
        s.WindowBorderSize = 0.0f;
        ImVec4* c = s.Colors;
        c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.05f, 0.09f, 0.88f);
        c[ImGuiCol_Button] = ImVec4(0.75f, 0.33f, 0.08f, 1.0f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.95f, 0.47f, 0.12f, 1.0f);
        c[ImGuiCol_ButtonActive] = ImVec4(1.0f, 0.6f, 0.2f, 1.0f);
        c[ImGuiCol_FrameBg] = ImVec4(0.18f, 0.15f, 0.22f, 1.0f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.21f, 0.3f, 1.0f);
        c[ImGuiCol_SliderGrab] = ImVec4(1.0f, 0.55f, 0.15f, 1.0f);
        c[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.7f, 0.3f, 1.0f);
        c[ImGuiCol_CheckMark] = ImVec4(1.0f, 0.6f, 0.2f, 1.0f);
    }

    // Text with a soft dark shadow, so it reads on any background.
    static void ShadowText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 color, const std::string& text) {
        const ImU32 shadow = IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) & 0xFF) & 0xB0FFFFFF;
        dl->AddText(font, size, ImVec2(pos.x + 2, pos.y + 2), shadow, text.c_str());
        dl->AddText(font, size, pos, color, text.c_str());
    }
    static ImVec2 TextSize(ImFont* font, float size, const std::string& text) {
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    }
    void CenteredText(ImDrawList* dl, ImFont* font, float size, float y, ImU32 color, const std::string& text) {
        const ImVec2 ts = TextSize(font, size, text);
        ShadowText(dl, font, size, ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, y), color, text);
    }

    bool BigButton(const char* label, float width) {
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - width) * 0.5f);
        return ImGui::Button(label, ImVec2(width, 0));
    }

    void DrawUi() {
        const ImGuiIO& io = ImGui::GetIO();
        const float k = io.FontGlobalScale;
        ImDrawList* dl = ImGui::GetBackgroundDrawList(); // under the menu windows
        const ImVec2 screen = io.DisplaySize;

        // Red flash when hurt, darkness when the flame is out
        if (m_flash > 0.0f) dl->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(180, 20, 10, int(90 * m_flash)));
        if (m_state == State::Lost) dl->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(0, 0, 0, 150));

        if (m_state == State::Playing || m_state == State::Paused) DrawHud(dl, k);
        if (m_state == State::Title) DrawTitle(dl, k);
        if (m_state == State::Paused) DrawPause(k);
        if (m_state == State::Won || m_state == State::Lost) DrawEnd(dl, k);
    }

    void DrawHud(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        // Flame bar (top centre)
        const float w = 460.0f * k, h = 26.0f * k, x = (screen.x - w) * 0.5f, y = 26.0f * k;
        const float frac = std::clamp(m_torch / kTorchMax, 0.0f, 1.0f);
        const bool low = m_torch < kLowTorch && !m_shrineLit;
        const float pulse = low ? 0.5f + 0.5f * std::sin(m_elapsed * 10.0f) : 0.0f;
        dl->AddRectFilled(ImVec2(x - 4 * k, y - 4 * k), ImVec2(x + w + 4 * k, y + h + 4 * k), IM_COL32(0, 0, 0, 150), 12 * k);
        const ImU32 left = low ? IM_COL32(220, 40 + int(60 * pulse), 20, 255) : IM_COL32(255, 120, 20, 255);
        const ImU32 right = low ? IM_COL32(255, 80, 30, 255) : IM_COL32(255, 210, 90, 255);
        if (frac > 0.0f) dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w * frac, y + h), left, right, right, left);
        const std::string flame = m_shrineLit ? "The shrine is lit!" : std::format("Flame  {:.0f}s", std::ceil(m_torch));
        const ImVec2 ts = TextSize(m_fontSmall, 23.0f * k, flame);
        ShadowText(dl, m_fontSmall, 23.0f * k, ImVec2((screen.x - ts.x) * 0.5f, y + h + 8 * k), IM_COL32(255, 235, 210, 255), flame);

        // Embers (top left) with a little glowing dot
        const ImVec2 dot(40 * k, 44 * k);
        dl->AddCircleFilled(dot, 16 * k, IM_COL32(255, 120, 20, 70));
        dl->AddCircleFilled(dot, 9 * k, IM_COL32(255, 170, 60, 255));
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(64 * k, 26 * k), IM_COL32(255, 240, 220, 255),
                   std::format("{} / {}", m_collected, kEmberTotal));
        // Time (top right)
        const std::string t = FormatTime(m_elapsed);
        const ImVec2 tt = TextSize(m_fontBody, 30.0f * k, t);
        ShadowText(dl, m_fontBody, 30.0f * k, ImVec2(screen.x - tt.x - 30 * k, 26 * k), IM_COL32(220, 220, 240, 255), t);

        // Message
        if (m_messageTimer > 0.0f && m_state == State::Playing) {
            const int a = int(255 * std::min(1.0f, m_messageTimer * 2.0f));
            CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.22f, IM_COL32(255, 220, 160, a), m_message);
        }

        // Guide marker: the nearest ember (or the shrine once all are gathered).
        if (m_state == State::Playing) DrawMarker(dl, k);
        ShadowText(dl, m_fontSmall, 20.0f * k, ImVec2(30 * k, screen.y - 40 * k), IM_COL32(200, 200, 210, 160),
                   "WASD move  -  Shift run  -  Space jump  -  Esc pause");
    }

    void DrawMarker(ImDrawList* dl, float k) {
        const glm::vec3 pos = m_player.Local().position;
        std::optional<glm::vec3> target;
        if (m_collected == kEmberTotal) target = kShrine + glm::vec3(0, 2.5f, 0);
        else {
            float best = 1e9f;
            for (auto [e, t, em] : m_world.View<TransformComponent, EmberComponent>().each()) {
                const float d = glm::length(t.local.position - pos);
                if (d < best) best = d, target = t.local.position;
            }
        }
        if (!target) return;
        glm::mat4 view, proj;
        glm::vec3 eye;
        if (!m_world.CameraMatrices(GetWindow().AspectRatio(), view, proj, eye)) return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        glm::vec4 clip = proj * view * glm::vec4(*target + glm::vec3(0, 0.6f, 0), 1.0f);
        const float dist = glm::length(*target - pos);
        const bool behind = clip.w <= 0.0f;
        glm::vec2 ndc = glm::vec2(clip) / std::abs(clip.w);
        if (behind) ndc = -ndc;
        const bool onScreen = !behind && std::abs(ndc.x) < 0.95f && std::abs(ndc.y) < 0.9f;
        if (onScreen && dist < 4.0f) return; // right there: no need
        glm::vec2 p{(ndc.x * 0.5f + 0.5f) * screen.x, (0.5f - ndc.y * 0.5f) * screen.y};
        const ImU32 col = m_collected == kEmberTotal ? IM_COL32(255, 230, 120, 230) : IM_COL32(255, 160, 60, 220);
        if (onScreen) {
            const float s = 9.0f * k;
            dl->AddTriangleFilled(ImVec2(p.x - s, p.y - s * 1.6f), ImVec2(p.x + s, p.y - s * 1.6f), ImVec2(p.x, p.y), col);
            ShadowText(dl, m_fontSmall, 19.0f * k, ImVec2(p.x - 18 * k, p.y - 44 * k), col, std::format("{:.0f}m", dist));
        } else { // an arrow on the screen edge pointing the way
            const glm::vec2 c{screen.x * 0.5f, screen.y * 0.5f};
            glm::vec2 d = glm::normalize(p - c + glm::vec2(0.0001f));
            const float r = std::min(screen.x, screen.y) * 0.42f;
            const glm::vec2 a = c + d * r;
            const glm::vec2 side{-d.y, d.x};
            const float s = 16.0f * k;
            dl->AddTriangleFilled(ImVec2(a.x + d.x * s, a.y + d.y * s), ImVec2(a.x - d.x * s + side.x * s, a.y - d.y * s + side.y * s),
                                  ImVec2(a.x - d.x * s - side.x * s, a.y - d.y * s - side.y * s), col);
        }
    }

    void DrawTitle(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(screen.x, screen.y * 0.55f), IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 170),
                                    IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
        dl->AddRectFilledMultiColor(ImVec2(0, screen.y * 0.6f), ImVec2(screen.x, screen.y), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                    IM_COL32(0, 0, 0, 200), IM_COL32(0, 0, 0, 200));
        const float glow = 0.75f + 0.25f * std::sin(float(m_world.Time()) * 2.0f);
        CenteredText(dl, m_fontTitle, 110.0f * k, screen.y * 0.12f, IM_COL32(255, int(130 + 60 * glow), 40, 255), "FOX & EMBERS");
        CenteredText(dl, m_fontBody, 28.0f * k, screen.y * 0.12f + 125 * k, IM_COL32(230, 220, 255, 230),
                     "Gather the embers.  Keep your flame alive.  Light the shrine.");
        const int a = int(155 + 100 * std::sin(float(m_world.Time()) * 3.0f));
        CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.72f, IM_COL32(255, 230, 190, a), "Click or press ENTER to begin");
        CenteredText(dl, m_fontSmall, 22.0f * k, screen.y * 0.72f + 52 * k, IM_COL32(200, 200, 215, 210),
                     "Mouse: look    WASD / arrows: move    Shift: run    Space: jump    Esc: pause    F11: full screen");
        if (m_settings.bestTime > 0.0f)
            CenteredText(dl, m_fontSmall, 24.0f * k, screen.y * 0.72f + 92 * k, IM_COL32(255, 210, 120, 230),
                         std::format("Best time  {}", FormatTime(m_settings.bestTime)));
        CenteredText(dl, m_fontSmall, 18.0f * k, screen.y - 34 * k, IM_COL32(160, 160, 180, 180),
                     "Made with the Ember engine   -   Esc on this screen quits");
    }

    void DrawPause(float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(520 * k, 0));
        ImGui::Begin("##pause", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::PushFont(m_fontHeader);
        const char* title = "PAUSED";
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(title).x) * 0.5f);
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", title);
        ImGui::PopFont();
        ImGui::PushFont(m_fontSmall);
        const float bw = 300 * k;
        if (BigButton("Resume", bw)) SetState(State::Playing);
        if (BigButton("Restart", bw)) Restart();
        if (BigButton("Quit to title", bw)) EnterTitle();
        if (BigButton("Quit game", bw)) Quit();
        ImGui::Separator();
        bool changed = false;
        ImGui::SetNextItemWidth(-160 * k);
        changed |= ImGui::SliderFloat("Volume", &m_settings.volume, 0.0f, 1.0f, "%.2f");
        ImGui::SetNextItemWidth(-160 * k);
        changed |= ImGui::SliderFloat("Mouse speed", &m_settings.sensitivity, 0.2f, 3.0f, "%.1f");
        changed |= ImGui::Checkbox("Invert mouse Y", &m_settings.invertY);
        ImGui::SameLine();
        if (ImGui::Checkbox("Music", &m_settings.music)) {
            changed = true;
            if (Entity m = m_world.Find("Music")) m.Get<AudioSourceComponent>().volume = m_settings.music ? 0.32f : 0.0f;
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Full screen", &m_settings.fullscreen)) {
            changed = true;
            GetWindow().SetFullscreen(m_settings.fullscreen);
        }
        if (changed) {
            Audio::SetMasterVolume(m_settings.volume);
            SaveSettings();
        }
        ImGui::PopFont();
        ImGui::End();
    }

    void DrawEnd(ImDrawList* dl, float k) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const bool won = m_state == State::Won;
        dl->AddRectFilled(ImVec2(0, screen.y * 0.18f), ImVec2(screen.x, screen.y * 0.66f), IM_COL32(5, 3, 12, 170));
        CenteredText(dl, m_fontHeader, 72.0f * k, screen.y * 0.22f, won ? IM_COL32(255, 200, 80, 255) : IM_COL32(170, 170, 210, 255),
                     won ? "THE SHRINE BURNS BRIGHT" : "YOUR FLAME WENT OUT");
        if (won) {
            CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.36f, IM_COL32(255, 240, 220, 255),
                         std::format("All {} embers in {}", kEmberTotal, FormatTime(m_finalTime)));
            CenteredText(dl, m_fontBody, 28.0f * k, screen.y * 0.36f + 48 * k,
                         m_newBest ? IM_COL32(255, 210, 90, 255) : IM_COL32(210, 210, 230, 230),
                         m_newBest ? "A new best time!" : std::format("Best  {}", FormatTime(m_settings.bestTime)));
        } else {
            CenteredText(dl, m_fontBody, 34.0f * k, screen.y * 0.36f, IM_COL32(230, 230, 245, 255),
                         std::format("You gathered {} of {} embers", m_collected, kEmberTotal));
            CenteredText(dl, m_fontSmall, 24.0f * k, screen.y * 0.36f + 48 * k, IM_COL32(200, 200, 220, 220),
                         std::format("Tip: each ember adds {:.0f} seconds. Plan a route, and watch for the wardens.", kEmberRefill));
        }
        const int a = int(155 + 100 * std::sin(float(m_world.Time()) * 3.0f));
        CenteredText(dl, m_fontBody, 30.0f * k, screen.y * 0.56f, IM_COL32(255, 230, 190, a), "ENTER to play again   -   Esc for the title");
    }

private:
    World m_world;
    State m_state = State::Title;
    Entity m_player, m_fox, m_tailTip, m_flame, m_dust, m_camera, m_titleCam;
    std::shared_ptr<Mesh> m_cube, m_ball;
    MaterialRef m_stone, m_darkStone, m_iron, m_emberMat, m_crateMat;

    int m_embersLeft = 0, m_collected = 0;
    float m_torch = kTorchMax, m_elapsed = 0.0f, m_finalTime = 0.0f;
    bool m_shrineLit = false, m_newBest = false;
    float m_endTimer = 0.0f, m_hurtCooldown = 0.0f, m_lowTick = 0.0f, m_flash = 0.0f, m_lastPhase = 0.0f;
    glm::vec3 m_checkpoint = kSpawn;
    float m_checkpointTimer = 0.0f;
    std::string m_message;
    float m_messageTimer = 0.0f;
    float m_titleAngle = 0.0f;

    // Testing
    bool m_skipTitle = false, m_playtest = false, m_jumped = false, m_noRender = false, m_profile = false;
    bool m_ledgeTest = false, m_ledgeStarted = false;
    float m_ledgeMaxY = 0.0f;
    float m_profileTimer = 0.0f;
    std::optional<float> m_rideStart;
    float m_logTimer = 0.0f;
    float m_shotAt = 0.0f, m_shotClock = 0.0f;
    bool m_shotTaken = false, m_takeShot = false;
    std::string m_shotPath, m_preview;
};

// ==========================================================================================
int main(int argc, char** argv) {
    try {
        SetLogFile((UserDir() / "foxembers.log").string()); // for bug reports
        ApplicationDesc desc;
        desc.window.title = "Fox & Embers";
        desc.window.width = 1280;
        desc.window.height = 720;
        FoxEmbers game(desc, argc, argv);
        return game.Run();
    } catch (const std::exception& e) {
        EMBER_ERROR("Fatal: {}", e.what());
        const std::string text = std::format("Fox & Embers could not start:\n\n{}\n\nDetails are in {}", e.what(),
                                             (UserDir() / "foxembers.log").string());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Fox & Embers", text.c_str(), nullptr);
        return 1;
    }
}
