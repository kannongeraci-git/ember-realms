// Sandbox: the test game for Ember.
//
// Milestone 9: the walking player is an animated fox (idle/walk/run blended by speed, dust at its
// feet), Sponza has burning braziers (fire, smoke, sparks, flickering light) and a patrolling
// CesiumMan driven by Lua. --anim-test walks and runs the fox through Sponza and checks it all.
//
// Milestone 8: it opens in the Ember editor. Build a level with the Create menu, the
// Hierarchy, the Inspector, gizmos and the Assets panel, then press Play. F12 hides the
// editor and plays full-screen (F12 again brings it back). --no-editor starts the plain game.
//
// Milestone 7: audio (miniaudio), Lua scripting (sol2) and scene save/load (JSON). Scenes:
//   1  Showroom   - truck, helmet, ducks, point lights (fly camera).
//   2  Sponza     - walk through the atrium (mesh collider), a crackling fire, crates and balls.
//   3  Stress     - 10,000 spinning, waving entities (fly camera).
//   4  Playground - crate towers, a Lua-scripted drone and lift, wind, sound effects.
//
// F6 saves the current scene to saves/scene.json next to the .exe; F7 loads it back.
// Lua scripts live in assets/scripts; edit them next to the .exe and press F5 to reload.
//
// Walking scenes (2, 4): WASD move, Shift run, Space jump, hold right mouse or Tab to look,
//           wheel = camera distance, left click = shove what's under the crosshair,
//           F = throw a ball, R = reset the scene.
// Fly scenes (1, 3): WASD + Q/E fly, Shift = fast, wheel = speed.
// Everywhere: arrow keys = sun, - / = = exposure, F1 wireframe, F2 stats, F3 culling,
//           F4 shadows, F5 reload shaders + Lua scripts, F6 save scene, F7 load scene,
//           F8 audio test (logs the device and plays a chime), Esc quit.
// Command line: --scene sponza | stress | playground, --no-editor,
//               --save-test (save/load round trip check), --editor-test (builds a level via the editor)

#include <ember/Ember.h>
#include <ember/editor/Editor.h>

#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <vector>

using namespace ember;

// ---------------------------------------------------------------------------------------
// Game-side components: plain data, no behaviour.
// ---------------------------------------------------------------------------------------
struct SpinComponent {
    glm::vec3 axis{0.0f, 1.0f, 0.0f};
    float speed = 1.0f; // radians per second
};

struct WaveComponent {
    float baseY = 0.0f;
    float phase = 0.0f;
    float amplitude = 0.5f;
};


namespace {
constexpr const char* kSponzaPath = "samples/Sponza/Sponza.gltf";

float FitScale(const Model& m, float size) {
    const glm::vec3 extent = m.boundsMax - m.boundsMin;
    const float largest = std::max({extent.x, extent.y, extent.z});
    return largest > 0.0f ? size / largest : 1.0f;
}

// Rotation that points an entity's -Z (its "forward") along `dir`.
glm::quat LookAlong(glm::vec3 dir) { return glm::quatLookAt(glm::normalize(dir), glm::vec3(0, 1, 0)); }
} // namespace

class Sandbox final : public Application {
public:
    Sandbox(ApplicationDesc desc, int argc, char** argv) : Application(std::move(desc), argc, argv) {
        for (int i = 1; i < argc; ++i) {
            if (i + 1 < argc && std::strcmp(argv[i], "--scene") == 0) m_startScene = argv[i + 1];
            if (std::strcmp(argv[i], "--demo-walk") == 0) m_demoWalk = true; // automated test: walk into the pyramid
            if (std::strcmp(argv[i], "--save-test") == 0) m_saveTest = true;  // automated test: save/load round trip
            if (std::strcmp(argv[i], "--no-editor") == 0) m_useEditor = false;
            if (std::strcmp(argv[i], "--editor-test") == 0) m_editorTest = true; // automated test: build a level in the editor
            if (std::strcmp(argv[i], "--anim-test") == 0) m_animTest = true;     // automated test: animation + particles
            if (i + 1 < argc && std::strcmp(argv[i], "--test-shot") == 0) m_testShot = argv[i + 1]; // screenshot mid-test
        }
    }

protected:
    enum class SceneId { Showroom, Sponza, Stress, Playground };

    void OnInit() override {
        // --- Systems: registered once, run every frame in this order ---------------
        m_world.AddSystem(SystemPhase::Update, "Spin", [](World& w, float dt) {
            for (auto [e, t, spin] : w.View<TransformComponent, SpinComponent>().each())
                t.local.Rotate(spin.speed * dt, spin.axis);
        });
        m_world.AddSystem(SystemPhase::Update, "Wave", [this](World& w, float) {
            const float time = float(Time());
            for (auto [e, t, wave] : w.View<TransformComponent, WaveComponent>().each())
                t.local.position.y = wave.baseY + wave.amplitude * std::sin(time * 1.6f + wave.phase);
        });

        // Game components must be registered to be saved in scene files (F6 / F7).
        SceneSerializer::RegisterComponent<SpinComponent>(
            "Spin", [](const SpinComponent& c, nlohmann::json& j) { j = {{"axis", ToJson(c.axis)}, {"speed", c.speed}}; },
            [](const nlohmann::json& j, SpinComponent& c) {
                c.axis = Vec3FromJson(j.at("axis"));
                c.speed = j.value("speed", 1.0f);
            });
        SceneSerializer::RegisterComponent<WaveComponent>(
            "Wave",
            [](const WaveComponent& c, nlohmann::json& j) {
                j = {{"baseY", c.baseY}, {"phase", c.phase}, {"amplitude", c.amplitude}};
            },
            [](const nlohmann::json& j, WaveComponent& c) {
                c.baseY = j.value("baseY", 0.0f);
                c.phase = j.value("phase", 0.0f);
                c.amplitude = j.value("amplitude", 0.5f);
            });

        if (m_saveTest) {
            RunSaveTest();
            return;
        }
        if (m_animTest) {
            if (!LoadSponza()) LoadPlayground();
            EMBER_INFO("Animation test: idle, walk, run, stop - logging every half second");
        } else if (m_startScene == "stress") LoadStress();
        else if (m_startScene == "sponza" && LoadSponza()) {}
        else if (m_startScene == "playground") LoadPlayground();
        else LoadShowroom();

        if (m_useEditor && !m_demoWalk && !m_animTest) CreateEditor();
        else EMBER_INFO("Keys: 1 showroom, 2 Sponza (walk), 3 stress test, 4 physics playground, F2 stats");
    }

    // --- Editor ---------------------------------------------------------------------
    void CreateEditor() {
        m_editor = std::make_unique<Editor>(*this, m_world);
        m_editor->scenes = {
            {"1  Showroom", [this] { LoadShowroom(); EditorCameraFromGame(); }},
            {"2  Sponza (walk)", [this] { LoadSponza(); EditorCameraFromGame(); }},
            {"3  Stress test (10k)", [this] { LoadStress(); EditorCameraFromGame(); }},
            {"4  Physics playground", [this] { LoadPlayground(); EditorCameraFromGame(); }},
        };
        m_editor->onSceneChanged = [this] { AfterSceneLoaded(); };
        EditorCameraFromGame();
        EMBER_INFO("Ember editor: build with the Create menu, press Play to run the game, F12 = full-screen game");
    }

    // Start the editor's camera where the game's camera is, so a loaded scene is in view.
    void EditorCameraFromGame() {
        if (!m_editor) return;
        m_world.RefreshTransforms();
        Entity cam = m_world.PrimaryCamera();
        if (!cam) return;
        const glm::mat4 w = m_world.ComputeWorldMatrix(cam);
        const glm::vec3 fwd = glm::normalize(-glm::vec3(w[2]));
        glm::vec3 pos(w[3]);
        if (m_player) pos = m_player.Local().position + glm::vec3(0, 3, 0) - fwd * 6.0f; // over the shoulder
        m_editor->PlaceEditorCamera(pos, glm::degrees(std::atan2(fwd.z, fwd.x)),
                                    glm::degrees(std::asin(std::clamp(fwd.y, -1.0f, 1.0f))));
    }

    bool GameHasInput() const { return !m_editor || m_editor->SimulationRunning(); }

    void OnEvent(const SDL_Event& e) override {
        if (m_editor) m_editor->ProcessEvent(e);
    }

    void OnPostRender() override {
        if (m_editor) m_editor->EndFrame();
        if (m_takeShot && !m_testShot.empty()) {
            m_takeShot = false;
            Renderer::SaveScreenshot(m_testShot, GetWindow().Width(), GetWindow().Height());
        }
    }

    // Milestone-8 done-test: build a small level purely through editor commands (the same
    // functions the menus, panels and gizmo call), save it, play it, stop, and check that the
    // scene came back exactly as it was.
    void RunEditorTestStep() {
        ++m_testFrame;
        Editor& ed = *m_editor;
        auto log = [&](const char* step) { EMBER_INFO("Editor test [{}]: {} - {} entities", m_testFrame, step, m_world.EntityCount()); };
        if (m_testFrame == 2) {
            ed.NewScene();
            ed.PlaceEditorCamera({0.0f, 7.0f, 15.0f}, -90.0f, -24.0f);
            Entity floor = m_world.Find("Ground");
            if (floor) floor.Local().scale = glm::vec3(3.0f, 1.0f, 3.0f);
            for (int i = 0; i < 5; ++i) {
                Entity c = ed.Create("Crate");
                c.Local().position = {-4.0f + 0.15f * float(i), 0.5f + 1.05f * float(i), -1.0f};
            }
            Entity cube = ed.Create("Cube");
            cube.Local().position = {3.0f, 1.0f, -2.0f};
            cube.Local().scale = {2.0f, 2.0f, 2.0f};
            auto& mat = *cube.Get<MeshRendererComponent>().material;
            mat.Set("u_BaseColor", glm::vec4(0.2f, 0.5f, 0.9f, 1.0f));
            cube.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
            Entity ball = ed.Create("Ball");
            ball.Local().position = {3.0f, 6.0f, -2.0f};
            Entity light = ed.Create("Point Light");
            light.Local().position = {0.0f, 2.5f, 1.0f};
            Entity brazier = ed.Create("Brazier");
            brazier.Local().position = {-1.5f, 0.0f, 1.5f};
            Entity magic = ed.Create("fx:Magic");
            magic.Local().position = {1.6f, 1.2f, 1.8f};
            ed.InstantiateModel("assets/models/DamagedHelmet.glb", {0.0f, 1.5f, -3.0f});
            Entity player = ed.Create("Player");
            player.Local().position = {0.0f, 0.0f, 4.0f};
            log("level built");
            const auto before = m_world.EntityCount();
            ed.Select(cube);
            ed.DuplicateSelected();
            const auto withDup = m_world.EntityCount();
            ed.Undo();
            const auto afterUndo = m_world.EntityCount();
            ed.Redo();
            ed.Undo();
            EMBER_INFO("Editor test: duplicate {} -> {}, undo -> {} ({})", before, withDup, afterUndo,
                       withDup == before + 1 && afterUndo == before ? "PASS" : "FAIL");
            ed.SaveScene("saves/editor_test.json");
            ed.Select(m_world.Find("Crate"));
        } else if (m_testFrame == 40) {
            m_testBeforePlay = SceneSerializer::ToJson(m_world).dump();
            ed.Play();
            log("play");
        } else if (m_testFrame == 160) {
            int fallen = 0;
            for (auto [e, n, t] : m_world.View<NameComponent, TransformComponent>().each())
                if (n.name == "Crate" && t.local.position.y < 4.0f) ++fallen;
            Entity ball = m_world.Find("Ball");
            EMBER_INFO("Editor test: while playing, ball y={:.2f} (dropped from 6), crate tower physics running ({} crates low), "
                       "{} particles, {} skinned meshes drawn",
                       ball ? ball.Local().position.y : -1.0f, fallen, Particles::LiveCount(m_world), Renderer::Stats().skinned);
            ed.Stop();
            const bool same = SceneSerializer::ToJson(m_world).dump() == m_testBeforePlay;
            EMBER_INFO("Editor test: stop restores the edited scene -> {}", same ? "IDENTICAL (PASS)" : "DIFFERENT (FAIL)");
            nlohmann::json loaded;
            World probe;
            const bool reload = SceneSerializer::Load(probe, "saves/editor_test.json");
            EMBER_INFO("Editor test: saved level reloads -> {} ({} entities)", reload ? "PASS" : "FAIL", probe.EntityCount());
            ed.Select(m_world.Find("Cube"));
        }
    }

    // --- shared building blocks for the walking scenes ---------------------------------
    void EnsureSharedAssets() {
        if (m_cube) return;
        m_cube = std::shared_ptr<Mesh>(Mesh::Cube());
        m_ball = std::shared_ptr<Mesh>(Mesh::Sphere(0.5f, 24, 12));
        m_crateMat = Material::CreateLit("Crate");
        m_crateMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
        m_crateMat->Set("u_Roughness", 0.8f);
        m_ballMat = Material::CreateLit("Ball");
        m_ballMat->Set("u_BaseColor", glm::vec4(0.95f, 0.45f, 0.08f, 1.0f));
        m_ballMat->Set("u_Metallic", 0.0f);
        m_ballMat->Set("u_Roughness", 0.25f);
    }

    Entity SpawnCrate(glm::vec3 position, float size = 1.0f, float yawRadians = 0.0f) {
        Entity c = m_world.CreateEntity("Crate");
        c.Local().position = position;
        c.Local().rotation = glm::angleAxis(yawRadians, glm::vec3(0, 1, 0));
        c.Local().scale = glm::vec3(size);
        c.Add<MeshRendererComponent>(m_cube, m_crateMat);
        c.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box(glm::vec3(0.5f)), 20.0f * size * size * size));
        if (m_demoWalk) m_crateStart.push_back({c, position});
        return c;
    }

    Entity SpawnBall(glm::vec3 position, float radius = 0.4f) {
        Entity b = m_world.CreateEntity("Ball");
        b.Local().position = position;
        b.Local().scale = glm::vec3(radius * 2.0f);
        b.Add<MeshRendererComponent>(m_ball, m_ballMat);
        auto rb = RigidBodyComponent::Dynamic(Collider::Sphere(0.5f), 8.0f);
        rb.restitution = 0.5f;
        rb.angularDamping = 0.3f;
        b.Add<RigidBodyComponent>(rb);
        return b;
    }

    // A capsule character with a little "visor" so you can see which way it faces.
    Entity SpawnPlayer(glm::vec3 feet) {
        Entity player = m_world.CreateEntity("Player");
        player.Local().position = feet;
        m_spawnPoint = feet;
        player.Add<CharacterControllerComponent>();
        auto& move = player.AddScript<CharacterMovement>();

        float cameraHeight = 1.5f;
        if (Entity fox = AddFox(player)) {
            // The fox is ~0.8 m tall: a lower camera and speeds that suit its stride.
            auto& cc = player.Get<CharacterControllerComponent>();
            cc.height = 1.2f; // a bit taller than the fox: shorter capsules tend to slip past crates instead of shoving
            cc.radius = 0.35f;
            move.walkSpeed = 2.0f;
            move.runSpeed = 6.5f;
            cameraHeight = 0.7f;
            Entity dust = m_world.CreateEntity("FootDust", player); // puffs released by footsteps
            dust.Local().position = {0.0f, 0.05f, 0.0f};
            dust.Add<ParticleEmitterComponent>(ParticlePreset("Dust"));
        } else { // no fox model: the capsule from milestone 6
            auto bodyMat = Material::CreateLit("PlayerBody");
            bodyMat->Set("u_BaseColor", glm::vec4(0.15f, 0.45f, 0.9f, 1.0f));
            bodyMat->Set("u_Roughness", 0.4f);
            Entity body = m_world.CreateEntity("PlayerBody", player);
            body.Local().position = {0.0f, 0.9f, 0.0f};
            body.Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Capsule(0.35f, 0.55f)), bodyMat);
        }

        Entity cam = m_world.CreateEntity("Camera");
        cam.Add<CameraComponent>();
        auto& tp = cam.AddScript<ThirdPersonCamera>(player);
        tp.targetOffset = {0.0f, cameraHeight, 0.0f};
        tp.distance = cameraHeight < 1.0f ? 4.0f : 6.0f;

        // A small glowing dot that shows what the crosshair (screen centre) is pointing at.
        auto aimMat = Material::CreateLit("Aim");
        aimMat->Set("u_BaseColor", glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        aimMat->Set("u_Emissive", glm::vec3(1.0f, 0.2f, 0.1f) * 8.0f);
        Entity aim = m_world.CreateEntity("AimMarker");
        aim.Local().scale = glm::vec3(0.12f);
        aim.Add<MeshRendererComponent>(m_ball, aimMat);

        m_player = player;
        m_thrown.clear();
        m_pendingVelocity.clear();
        return player;
    }

    // --- milestone 9: animated characters and particle effects ------------------------
    // The fox (Khronos sample, CC0/CC BY): Survey, Walk and Run clips, blended by speed.
    Entity AddFox(Entity parent) {
        auto model = Assets::LoadModel("assets/models/Fox.glb");
        if (!model || model->animations.empty()) return {};
        Entity fox = m_world.Instantiate(*model, "FoxModel", parent);
        fox.Local().scale = glm::vec3(0.01f); // modelled in centimetres: ~0.8 m tall
        fox.Local().rotation = glm::angleAxis(glm::pi<float>(), glm::vec3(0, 1, 0)); // it faces +Z; Ember's forward is -Z
        auto& anim = fox.Get<AnimatorComponent>();
        anim.clip = "Survey";
        anim.blendSpace = {{"Survey", 0.0f}, {"Walk", 1.6f}, {"Run", 6.0f}};
        return fox;
    }

    // A stone brazier: fire, sparks and smoke, plus a flickering point light (and a crackle).
    Entity SpawnBrazier(glm::vec3 floor, bool sound) {
        static MaterialRef stone, iron;
        if (!stone) {
            stone = Material::CreateLit("BrazierStone");
            stone->Set("u_BaseColor", glm::vec4(0.42f, 0.4f, 0.37f, 1.0f));
            stone->Set("u_Roughness", 0.9f);
            iron = Material::CreateLit("BrazierIron");
            iron->Set("u_BaseColor", glm::vec4(0.08f, 0.07f, 0.07f, 1.0f));
            iron->Set("u_Metallic", 0.8f);
            iron->Set("u_Roughness", 0.5f);
        }
        Entity b = m_world.CreateEntity("Brazier");
        b.Local().position = floor;
        Entity pillar = m_world.CreateEntity("Pillar", b);
        pillar.Local().position = {0.0f, 0.45f, 0.0f};
        pillar.Local().scale = {0.4f, 0.9f, 0.4f};
        pillar.Add<MeshRendererComponent>(m_cube, stone);
        pillar.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        Entity bowl = m_world.CreateEntity("Bowl", b);
        bowl.Local().position = {0.0f, 0.95f, 0.0f};
        bowl.Local().scale = {0.7f, 0.12f, 0.7f};
        bowl.Add<MeshRendererComponent>(m_cube, iron);

        Entity fire = m_world.CreateEntity("Fire", b);
        fire.Local().position = {0.0f, 1.05f, 0.0f};
        fire.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
        fire.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.55f, 0.22f}, 14.0f, 7.0f, 0.45f});
        if (sound) fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.7f, true);
        Entity sparks = m_world.CreateEntity("Sparks", fire);
        sparks.Add<ParticleEmitterComponent>(ParticlePreset("Sparks"));
        Entity smoke = m_world.CreateEntity("Smoke", fire);
        smoke.Local().position = {0.0f, 0.5f, 0.0f};
        smoke.Add<ParticleEmitterComponent>(ParticlePreset("Smoke"));
        return b;
    }

    // CesiumMan (Khronos sample, CC BY) walking back and forth, driven by assets/scripts/patrol.lua.
    Entity SpawnWalker(glm::vec3 from, glm::vec3 to) {
        auto model = Assets::LoadModel("assets/models/CesiumMan.glb");
        if (!model || model->animations.empty()) return {};
        Entity walker = m_world.CreateEntity("Walker");
        walker.Local().position = from;
        Entity body = m_world.Instantiate(*model, "CesiumMan", walker);
        body.Local().rotation = glm::angleAxis(glm::radians(kWalkerYawOffset), glm::vec3(0, 1, 0));
        auto& lua = walker.AddScript<LuaScript>("assets/scripts/patrol.lua");
        lua.properties["from_x"] = double(from.x);
        lua.properties["from_z"] = double(from.z);
        lua.properties["to_x"] = double(to.x);
        lua.properties["to_z"] = double(to.z);
        lua.properties["speed"] = 1.1;
        lua.properties["walk_clip"] = model->animations.front()->name;
        return walker;
    }

    // Footsteps: when the fox runs, each time its gait passes a footfall, kick up some dust.
    void UpdateFootsteps() {
        if (!m_player.Valid()) return;
        Entity fox = m_player.FindChild("FoxModel");
        Entity dust = m_player.FindChild("FootDust");
        if (!fox || !dust) return;
        const auto& anim = fox.Get<AnimatorComponent>();
        const float phase = anim.Phase();
        const auto& cc = m_player.Get<CharacterControllerComponent>();
        const float speed = glm::length(glm::vec2(cc.velocity.x, cc.velocity.z));
        const bool footfall = (m_lastPhase < 0.5f && phase >= 0.5f) || phase < m_lastPhase;
        if (footfall && cc.onGround && speed > 3.0f) dust.Get<ParticleEmitterComponent>().Burst(speed > 5.0f ? 8 : 4);
        m_lastPhase = phase;
    }

    // Milestone-9 done-test: an animated character walks (and runs) through a level with particle effects.
    void RunAnimTest(float dt) {
        if (!m_player.Valid()) return;
        m_animTestTime += dt;
        const float t = m_animTestTime;
        auto* move = [&]() -> CharacterMovement* {
            for (auto& sc : m_player.Get<ScriptComponent>().scripts)
                if (auto* m = dynamic_cast<CharacterMovement*>(sc.get())) return m;
            return nullptr;
        }();
        if (!move) return;
        // Idle, walk away from the camera, turn and run back, stop.
        if (t < 1.5f) move->autopilot = glm::vec3(0.0f);
        else if (t < 4.5f) move->autopilot = {-1.0f, 0.0f, 0.0f}, move->autopilotRun = false;
        else if (t < 6.1f) move->autopilot = {1.0f, 0.0f, 0.0f}, move->autopilotRun = true;
        else move->autopilot = glm::vec3(0.0f);
        if (!m_testShot.empty() && !m_shotTaken && t >= 4.4f) m_takeShot = m_shotTaken = true;

        Entity fox = m_player.FindChild("FoxModel");
        if (!fox) return;
        // Track the hip bone: if the skeleton animates, its rotation keeps changing.
        if (Entity hip = fox.FindChild("b_Hip_01")) {
            const glm::quat r = hip.Local().rotation;
            if (m_haveHip) m_hipMotion += glm::length(glm::vec4(r.x - m_lastHip.x, r.y - m_lastHip.y, r.z - m_lastHip.z, r.w - m_lastHip.w));
            m_lastHip = r;
            m_haveHip = true;
        }
        const auto& anim = fox.Get<AnimatorComponent>();
        if (t >= 1.0f) {
            for (const auto& [name, w] : anim.weights) m_maxWeight[name] = std::max(m_maxWeight[name], w);
        }
        m_maxParticles = std::max(m_maxParticles, Particles::LiveCount(m_world));
        m_maxSkinned = std::max(m_maxSkinned, Renderer::Stats().skinned);
        m_logTimer += dt;
        if (m_logTimer >= 0.5f) {
            m_logTimer = 0.0f;
            std::string w;
            for (const auto& [name, weight] : anim.weights) w += std::format(" {}={:.2f}", name, weight);
            const auto& cc = m_player.Get<CharacterControllerComponent>();
            EMBER_INFO("Anim test t={:.1f}: fox at ({:.1f}, {:.1f}) speed {:.1f} |{} | {} particles ({} drawn), {} skinned meshes drawn",
                       t, m_player.Local().position.x, m_player.Local().position.z,
                       glm::length(glm::vec2(cc.velocity.x, cc.velocity.z)), w, Particles::LiveCount(m_world), Renderer::Stats().particles,
                       Renderer::Stats().skinned);
        }
        if (t >= 7.5f && !m_animTestDone) {
            m_animTestDone = true;
            const float travelled = glm::length(m_player.Local().position - m_spawnPoint);
            Entity walker = m_world.Find("Walker");
            const bool pass = m_hipMotion > 0.5f && m_maxWeight["Walk"] > 0.5f && m_maxWeight["Run"] > 0.5f &&
                              m_maxParticles > 50 && m_maxSkinned >= 1;
            EMBER_INFO("Anim test result: hip bone moved {:.2f} (quaternion distance), peak weights Survey {:.2f} Walk {:.2f} "
                       "Run {:.2f}, {} live particles at peak, {} skinned meshes per frame, {} | -> {}",
                       m_hipMotion, m_maxWeight["Survey"], m_maxWeight["Walk"], m_maxWeight["Run"], m_maxParticles,
                       m_maxSkinned, walker ? std::format("walker at x={:.1f}", walker.Local().position.x) : "no walker",
                       pass ? "PASS" : "FAIL");
            (void)travelled;
        }
    }

    // Walking-scene interaction: aim with the camera, click to shove, F to throw.
    void UpdateInteraction() {
        Entity cam = m_world.Find("Camera");
        Entity aim = m_world.Find("AimMarker");
        if (!cam || !aim || !m_player.Valid()) return;
        const glm::vec3 origin = cam.Local().position;
        const glm::vec3 dir = cam.Local().Forward();
        Physics& physics = m_world.GetPhysics();

        auto hit = physics.Raycast(origin, dir, 60.0f, m_player);
        auto& marker = aim.Get<MeshRendererComponent>();
        marker.visible = hit.has_value();
        if (hit) aim.Local().position = hit->point;

        if (hit && Input::WasMousePressed(MouseButton::Left)) {
            if (auto* rb = hit->entity.Valid() ? hit->entity.TryGet<RigidBodyComponent>() : nullptr;
                rb && rb->type == BodyType::Dynamic) {
                physics.AddImpulse(hit->entity, dir * (rb->mass > 0 ? rb->mass * 7.0f : 150.0f), hit->point);
                Audio::PlayAt("assets/audio/thud.wav", hit->point, 1.0f, 0.9f + 0.2f * float(std::rand() % 100) / 100.0f);
            }
        }
        if (auto* cc = m_player.TryGet<CharacterControllerComponent>(); cc && cc->onGround && Input::WasKeyPressed(SDL_SCANCODE_SPACE))
            Audio::Play("assets/audio/jump.wav", 0.5f);
        if (Input::WasKeyPressed(SDL_SCANCODE_F)) {
            Audio::Play("assets/audio/whoosh.wav", 0.7f);
            Entity ball = SpawnBall(origin + dir * 1.5f, 0.3f);
            ball.Get<RigidBodyComponent>().mass = 4.0f;
            m_pendingVelocity.push_back({ball, dir * 22.0f});
            m_thrown.push_back(ball);
            if (m_thrown.size() > 40) { // keep the scene tidy
                m_world.DestroyEntity(m_thrown.front());
                m_thrown.erase(m_thrown.begin());
            }
        }
        // Bodies are created on the next physics tick, so velocities are applied one frame later.
        for (auto it = m_pendingVelocity.begin(); it != m_pendingVelocity.end();) {
            if (it->first.Valid() && it->first.Get<RigidBodyComponent>().bodyId != std::numeric_limits<std::uint32_t>::max()) {
                physics.SetLinearVelocity(it->first, it->second);
                it = m_pendingVelocity.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Every scene starts with a camera entity driven by the FlyCamera script.
    FlyCamera& CreateCamera(glm::vec3 position, float yaw, float pitch, float speed) {
        Entity cam = m_world.CreateEntity("Camera");
        cam.Add<CameraComponent>();
        FlyCamera& fly = cam.AddScript<FlyCamera>(position, yaw, pitch);
        fly.moveSpeed = speed;
        return fly;
    }

    // The sun is an entity with a directional light; its rotation aims it.
    // Azimuth/elevation in degrees, so the arrow keys can move it around the sky.
    Entity CreateSun(float azimuth, float elevation, glm::vec3 color, float intensity) {
        Entity sun = m_world.CreateEntity("Sun");
        sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, color, intensity});
        m_sunAzimuth = azimuth;
        m_sunElevation = elevation;
        AimSun();
        return sun;
    }
    void AimSun() {
        if (Entity sun = m_world.Find("Sun")) {
            const float az = glm::radians(m_sunAzimuth), el = glm::radians(m_sunElevation);
            const glm::vec3 toSun{std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az)};
            sun.Local().rotation = LookAlong(-toSun);
        }
    }

    // After F7 (or the save test) rebuilds the world, re-find the things the sandbox tracks.
    void AfterSceneLoaded() {
        m_player = m_world.Find("Player");
        if (m_player) m_spawnPoint = m_player.Local().position;
        m_thrown.clear();
        m_pendingVelocity.clear();
        if (Entity sun = m_world.Find("Sun")) { // recover azimuth/elevation from the sun's direction
            const glm::vec3 toSun = -sun.Local().Forward();
            m_sunElevation = glm::degrees(std::asin(std::clamp(toSun.y, -1.0f, 1.0f)));
            m_sunAzimuth = glm::degrees(std::atan2(toSun.z, toSun.x));
        }
        EnsureSharedAssets();
    }

    // Milestone-7 done-test: build the playground, save it, load it back, save again:
    // the two files must be identical. Then let the Lua drone fly and confirm it moved.
    void RunSaveTest() {
        LoadPlayground();
        const nlohmann::json first = SceneSerializer::ToJson(m_world);
        SceneSerializer::Save(m_world, "saves/save_test.json");
        SceneSerializer::FromJson(m_world, first);
        AfterSceneLoaded();
        const nlohmann::json second = SceneSerializer::ToJson(m_world);
        const bool same = first.dump() == second.dump();
        EMBER_INFO("Save test: {} entities, {} bytes of JSON -> reload -> {}", first["entities"].size(), first.dump().size(),
                   same ? "IDENTICAL (PASS)" : "DIFFERENT (FAIL)");
        if (!same) SceneSerializer::Save(m_world, "saves/save_test_after.json");
        m_scene = SceneId::Playground;
        m_luaTest = true;
    }

    // ---------------------------------------------------------------------------------
    void LoadShowroom() {
        m_world.Clear();
        m_scene = SceneId::Showroom;
        m_player = {};
        m_world.environment = {};
        m_world.environment.fogDensity = 0.004f;
        m_world.environment.shadowDistance = 40.0f;
        m_world.environment.exposure = 0.85f;

        CreateCamera({0.0f, 4.5f, 11.0f}, -90.0f, -14.0f, 4.0f);
        CreateSun(-30.0f, 35.0f, {1.0f, 0.93f, 0.82f}, 3.2f); // in front of the camera: shadows fall toward you

        auto floorMat = Material::CreateLit("Floor");
        floorMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/floor_tiles.png"));
        floorMat->Set("u_Roughness", 0.85f);
        m_world.CreateEntity("Floor").Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Plane(60.0f, 30.0f)), floorMat);

        auto stoneMat = Material::CreateLit("Plinth");
        stoneMat->Set("u_BaseColor", glm::vec4(0.5f, 0.5f, 0.52f, 1.0f));
        stoneMat->Set("u_Roughness", 0.5f);
        Entity plinth = m_world.CreateEntity("Plinth");
        plinth.Local().position = {0.0f, 0.5f, 0.0f};
        plinth.Local().scale = {1.6f, 1.0f, 1.6f};
        plinth.Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Cube()), stoneMat);

        if (auto helmet = Assets::LoadModel("assets/models/DamagedHelmet.glb")) {
            Entity h = m_world.Instantiate(*helmet, "Helmet");
            h.Local().position = {0.0f, 2.0f, 0.0f};
            h.Local().scale = glm::vec3(FitScale(*helmet, 1.6f));
            h.Add<SpinComponent>(glm::vec3(0, 1, 0), 0.6f);
        }

        // Ducks ride a spinning pivot (parent/child transforms, now in the ECS).
        Entity pivot = m_world.CreateEntity("DuckPivot");
        pivot.Local().position = {0.0f, 2.0f, 0.0f};
        pivot.Add<SpinComponent>(glm::vec3(0, 1, 0), -0.8f);
        if (auto duck = Assets::LoadModel("assets/models/Duck.glb")) {
            const float s = FitScale(*duck, 0.8f);
            for (int i = 0; i < 6; ++i) {
                const float a = float(i) * glm::two_pi<float>() / 6.0f;
                Entity d = m_world.Instantiate(*duck, std::format("Duck{}", i), pivot);
                d.Local().position = {std::cos(a) * 2.6f, 0.0f, std::sin(a) * 2.6f};
                d.Local().rotation = glm::angleAxis(-a, glm::vec3(0, 1, 0));
                d.Local().scale = glm::vec3(s);
            }
        }

        // Truck: a spinning "driver" at the centre carries the truck around a circle.
        Entity driver = m_world.CreateEntity("TruckDriver");
        driver.Add<SpinComponent>(glm::vec3(0, 1, 0), 0.35f);
        if (auto truck = Assets::LoadModel("assets/models/CesiumMilkTruck.glb")) {
            Entity t = m_world.Instantiate(*truck, "Truck", driver);
            t.Local().position = {9.0f, 0.0f, 0.0f};
            t.Local().rotation = glm::angleAxis(glm::pi<float>(), glm::vec3(0, 1, 0));
            t.Local().scale = glm::vec3(1.3f);
            for (const char* name : {"Wheels", "Wheels.001"})
                if (Entity w = t.FindChild(name)) w.Add<SpinComponent>(glm::vec3(0, 1, 0), -4.0f);
        }

        // Two coloured point lights orbiting the plinth: Light components on child entities.
        Entity lightPivot = m_world.CreateEntity("LightPivot");
        lightPivot.Local().position = {0.0f, 1.2f, 0.0f};
        lightPivot.Add<SpinComponent>(glm::vec3(0, 1, 0), 1.1f);
        auto glowMesh = std::shared_ptr<Mesh>(Mesh::Sphere(0.12f, 16, 8));
        const glm::vec3 colors[2] = {{1.0f, 0.35f, 0.1f}, {0.2f, 0.5f, 1.0f}};
        for (int i = 0; i < 2; ++i) {
            Entity l = m_world.CreateEntity(std::format("PointLight{}", i), lightPivot);
            l.Local().position = {i == 0 ? 3.2f : -3.2f, 0.0f, 0.0f};
            l.Add<LightComponent>(LightComponent{LightComponent::Type::Point, colors[i], 25.0f, 7.0f});
            auto glow = Material::CreateLit(std::format("Glow{}", i));
            glow->Set("u_BaseColor", glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
            glow->Set("u_Emissive", colors[i] * 12.0f); // HDR: far brighter than white
            l.Add<MeshRendererComponent>(glowMesh, glow);
        }

        auto crateMat = Material::CreateLit("Crate");
        crateMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
        crateMat->Set("u_Roughness", 0.8f);
        auto cube = std::shared_ptr<Mesh>(Mesh::Cube());
        for (int i = 0; i < 12; ++i) {
            const float a = float(i) * glm::two_pi<float>() / 12.0f + 0.26f;
            Entity c = m_world.CreateEntity(std::format("Crate{}", i));
            c.Local().position = {std::cos(a) * 14.0f, 0.5f, std::sin(a) * 14.0f};
            c.Local().rotation = glm::angleAxis(a * 3.0f, glm::vec3(0, 1, 0));
            c.Add<MeshRendererComponent>(cube, crateMat);
        }
        EMBER_INFO("Scene: Showroom ({} entities)", m_world.EntityCount());
    }

    bool LoadSponza() {
        if (!fs::Exists(kSponzaPath)) {
            EMBER_WARN("Sponza not found at {} (next to the .exe). See README for how to get it.", kSponzaPath);
            return false;
        }
        auto sponza = Assets::LoadModel(kSponzaPath);
        if (!sponza) return false;

        m_world.Clear();
        m_scene = SceneId::Sponza;
        m_world.environment = {};
        m_world.environment.ambientIntensity = 0.35f; // indoors: much less sky reaches the walls
        m_player = {};
        m_world.environment.shadowDistance = 35.0f;
        m_world.environment.exposure = 1.3f;

        CreateSun(70.0f, 62.0f, {1.0f, 0.92f, 0.8f}, 7.0f); // high sun slanting through the open roof
        Entity level = m_world.Instantiate(*sponza, "Sponza");
        m_world.GetPhysics().AddMeshColliders(level); // the whole building becomes floor and walls

        EnsureSharedAssets();
        SpawnPlayer({5.0f, 0.5f, -0.3f});
        if (Entity cam = m_world.Find("Camera")) // start looking down the atrium
            for (auto& s : cam.Get<ScriptComponent>().scripts)
                if (auto* tp = dynamic_cast<ThirdPersonCamera*>(s.get())) tp->yaw = 90.0f;
        for (int i = 0; i < 4; ++i) SpawnCrate({-6.5f + i * 0.3f, 0.5f + i * 1.05f, 0.6f}, 1.0f, i * 0.3f);
        for (int i = 0; i < 6; ++i) SpawnBall({-11.5f + i * 0.8f, 1.0f, -0.6f}, 0.35f);

        // Four burning braziers down the atrium (inside the curtains), and a man pacing past them.
        for (float x : {-9.0f, -3.0f})
            for (float z : {-1.7f, 1.7f}) SpawnBrazier({x, 0.0f, z}, z > 0.0f);
        SpawnWalker({-10.0f, 0.0f, 1.0f}, {7.0f, 0.0f, 1.0f});
        EMBER_INFO("Scene: Sponza ({} entities)", m_world.EntityCount());
        return true;
    }

    // Milestone-6 done-test: a capsule character pushing stacks of physics crates around.
    void LoadPlayground() {
        m_world.Clear();
        m_scene = SceneId::Playground;
        m_world.environment = {};
        m_world.environment.fogDensity = 0.004f;
        m_world.environment.shadowDistance = 45.0f;
        m_world.environment.exposure = 0.9f;
        CreateSun(-40.0f, 50.0f, {1.0f, 0.93f, 0.82f}, 3.2f);
        EnsureSharedAssets();

        // Ground: the visual plane and a thick static box under it.
        auto floorMat = Material::CreateLit("Floor");
        floorMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/floor_tiles.png"));
        floorMat->Set("u_Roughness", 0.85f);
        m_world.CreateEntity("Floor").Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Plane(80.0f, 40.0f)), floorMat);
        Entity ground = m_world.CreateEntity("Ground");
        ground.Local().position = {0.0f, -0.5f, 0.0f};
        ground.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box({40.0f, 0.5f, 40.0f})));

        // Static scenery uses the same cube mesh, scaled; its collider scales with it.
        auto stoneMat = Material::CreateLit("Stone");
        stoneMat->Set("u_BaseColor", glm::vec4(0.55f, 0.55f, 0.58f, 1.0f));
        stoneMat->Set("u_Roughness", 0.7f);
        auto block = [&](const char* name, glm::vec3 pos, glm::vec3 size, glm::quat rot = glm::quat(1, 0, 0, 0)) {
            Entity e = m_world.CreateEntity(name);
            e.Local().position = pos;
            e.Local().rotation = rot;
            e.Local().scale = size;
            e.Add<MeshRendererComponent>(m_cube, stoneMat);
            e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
            return e;
        };

        // A brazier by the start and a walker pacing past the pyramid.
        SpawnBrazier({3.0f, 0.0f, 6.0f}, true);
        SpawnWalker({-10.0f, 0.0f, 0.0f}, {-2.0f, 0.0f, 0.0f});

        // Pyramid: 15 crates
        for (int row = 0; row < 5; ++row)
            for (int i = 0; i < 5 - row; ++i)
                SpawnCrate({-7.0f + i * 1.02f + row * 0.51f, 0.5f + row * 1.0f, -4.0f});
        // Tower: 2 x 2 x 6
        for (int y = 0; y < 6; ++y)
            for (int i = 0; i < 4; ++i)
                SpawnCrate({5.0f + (i % 2) * 1.02f, 0.5f + y * 1.0f, -6.0f + (i / 2) * 1.02f});
        // Wall: 8 x 4, bricks staggered
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 8; ++x)
                SpawnCrate({-4.0f + x * 1.02f + (y % 2) * 0.5f, 0.5f + y * 1.0f, -13.0f});
        // Balls to kick
        for (int i = 0; i < 8; ++i) SpawnBall({-2.0f + i * 0.9f, 0.5f, 2.5f});

        // Ramp, stairs and a moving platform
        block("Ramp", {11.0f, 0.75f, 2.0f}, {6.0f, 0.3f, 3.0f}, glm::angleAxis(glm::radians(15.0f), glm::vec3(0, 0, 1)));
        for (int i = 0; i < 6; ++i)
            block("Step", {-12.0f, 0.15f * (i + 1), 4.0f - i * 0.8f}, {3.0f, 0.3f * (i + 1), 0.8f});
        block("Landing", {-12.0f, 0.9f, -2.0f}, {3.0f, 1.8f, 3.0f});
        // The lift is a kinematic body moved by a Lua script.
        Entity lift = m_world.CreateEntity("Lift");
        lift.Local().position = {-12.0f, 1.65f, -5.5f};
        lift.Local().scale = {3.0f, 0.3f, 3.0f};
        lift.Add<MeshRendererComponent>(m_cube, stoneMat);
        lift.Add<RigidBodyComponent>(RigidBodyComponent::Kinematic(Collider::Box(glm::vec3(0.5f))));
        auto& liftScript = lift.AddScript<LuaScript>("assets/scripts/lift.lua");
        liftScript.properties = {{"bottom", 1.65}, {"top", 5.0}, {"period", 8.0}};
        block("HighLedge", {-12.0f, 4.85f, -9.5f}, {3.0f, 0.3f, 5.0f});

        // A blinking beacon on the ledge (beacon.lua) marks the goal.
        auto beaconMat = Material::CreateLit("Beacon");
        beaconMat->Set("u_BaseColor", glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        beaconMat->Set("u_Emissive", glm::vec3(1.0f, 0.75f, 0.1f) * 10.0f);
        Entity beacon = m_world.CreateEntity("Beacon");
        beacon.Local().position = {-12.0f, 5.6f, -10.5f};
        beacon.Local().scale = glm::vec3(0.5f);
        beacon.Add<MeshRendererComponent>(m_cube, beaconMat);
        beacon.AddScript<LuaScript>("assets/scripts/beacon.lua").properties = {{"spin", 2.0}, {"blink", 1.0}};

        // The drone: a glowing ball + point light, flown entirely by drone.lua.
        auto droneMat = Material::CreateLit("Drone");
        droneMat->Set("u_BaseColor", glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        droneMat->Set("u_Emissive", glm::vec3(0.3f, 0.8f, 1.0f) * 10.0f);
        Entity drone = m_world.CreateEntity("Drone");
        drone.Local().position = {6.0f, 3.0f, 0.0f};
        drone.Local().scale = glm::vec3(0.5f);
        drone.Add<MeshRendererComponent>(m_ball, droneMat);
        drone.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {0.3f, 0.8f, 1.0f}, 20.0f, 8.0f});
        drone.AddScript<LuaScript>("assets/scripts/drone.lua").properties = {{"radius", 7.0}, {"height", 3.0}, {"speed", 0.5}};

        // Wind everywhere (2D, looping, quiet).
        Entity ambience = m_world.CreateEntity("Ambience");
        auto& wind = ambience.Add<AudioSourceComponent>("assets/audio/wind_loop.wav", 0.35f, true);
        wind.spatial = false;

        SpawnPlayer({0.0f, 0.0f, 9.0f});
        EMBER_INFO("Scene: Physics playground ({} entities). WASD + Space, click to shove, F to throw", m_world.EntityCount());
    }

    // The done-test: 10,000 entities, each with Transform + MeshRenderer + Spin + Wave.
    void LoadStress() {
        m_world.Clear();
        m_scene = SceneId::Stress;
        m_player = {};
        m_world.environment = {};
        m_world.environment.fogDensity = 0.003f;
        m_world.environment.shadowDistance = 90.0f;

        CreateCamera({0.0f, 30.0f, 75.0f}, -90.0f, -28.0f, 15.0f);
        CreateSun(40.0f, 40.0f, {1.0f, 0.93f, 0.82f}, 3.2f);

        auto crateMat = Material::CreateLit("Crate");
        crateMat->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
        crateMat->Set("u_Roughness", 0.8f);
        auto ballMat = Material::CreateLit("Ball");
        ballMat->Set("u_BaseColor", glm::vec4(0.95f, 0.55f, 0.1f, 1.0f));
        ballMat->Set("u_Roughness", 0.3f);
        auto cube = std::shared_ptr<Mesh>(Mesh::Cube());
        auto ball = std::shared_ptr<Mesh>(Mesh::Sphere(0.5f, 16, 8));

        std::mt19937 rng(42);
        std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
        constexpr int side = 100; // 100 x 100 = 10,000
        constexpr float spacing = 1.6f;
        const float offset = (side - 1) * spacing * 0.5f;
        for (int z = 0; z < side; ++z)
            for (int x = 0; x < side; ++x) {
                Entity e = m_world.CreateEntity("Thing");
                e.Local().position = {x * spacing - offset, 0.0f, z * spacing - offset};
                const bool isBall = (x + z) % 7 == 0;
                e.Add<MeshRendererComponent>(isBall ? ball : cube, isBall ? ballMat : crateMat);
                glm::vec3 axis{unit(rng), unit(rng), unit(rng)};
                e.Add<SpinComponent>(glm::dot(axis, axis) > 1e-4f ? glm::normalize(axis) : glm::vec3(0, 1, 0),
                                     1.0f + 2.0f * std::abs(unit(rng)));
                e.Add<WaveComponent>(0.0f, (x + z) * 0.18f, 0.8f);
            }
        m_fpsAccum = 0.0;
        m_fpsFrames = 0;
        EMBER_INFO("Scene: Stress test ({} entities)", m_world.EntityCount());
    }

    // ---------------------------------------------------------------------------------
    void OnFixedUpdate(float dt) override {
        if (GameHasInput()) m_world.FixedUpdate(dt);
    }

    void OnUpdate(float dt) override {
        if (Input::WasKeyPressed(SDL_SCANCODE_F12) && m_useEditor && !m_demoWalk && !m_saveTest && !m_animTest) {
            if (!m_editor) CreateEditor();
            else if (m_editor->Enabled()) {
                if (!m_editor->Playing()) m_editor->Play();
                m_editor->SetEnabled(false);
            } else {
                m_editor->SetEnabled(true);
            }
        }
        if (m_editor) {
            m_editor->BeginFrame(dt);
            if (m_editorTest) RunEditorTestStep();
            if (!m_editor->SimulationRunning()) { // editing: only animation + particles preview run
                m_editor->UpdateEditMode(dt);
                m_editor->DrawUi();
                return;
            }
        }
        UpdateGame(dt);
        if (m_editor) m_editor->DrawUi();
    }

    void UpdateGame(float dt) {
        if (Input::WasKeyPressed(SDL_SCANCODE_1) && m_scene != SceneId::Showroom) LoadShowroom();
        if (Input::WasKeyPressed(SDL_SCANCODE_2) && m_scene != SceneId::Sponza) LoadSponza();
        if (Input::WasKeyPressed(SDL_SCANCODE_3) && m_scene != SceneId::Stress) LoadStress();
        if (Input::WasKeyPressed(SDL_SCANCODE_4) && m_scene != SceneId::Playground) LoadPlayground();
        if (Input::WasKeyPressed(SDL_SCANCODE_R)) { // reset the current scene
            if (m_scene == SceneId::Playground) LoadPlayground();
            else if (m_scene == SceneId::Sponza) LoadSponza();
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_F1)) Renderer::SetWireframe(m_wireframe = !m_wireframe);
        if (Input::WasKeyPressed(SDL_SCANCODE_F3)) {
            Renderer::SetCulling(m_culling = !m_culling);
            EMBER_INFO("Frustum culling {}", m_culling ? "ON" : "OFF");
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_F4)) {
            m_world.environment.shadows = !m_world.environment.shadows;
            EMBER_INFO("Shadows {}", m_world.environment.shadows ? "ON" : "OFF");
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_F5)) {
            Assets::ReloadShaders();
            Scripting::ReloadAll(m_world);
        }
        if (Input::WasKeyPressed(SDL_SCANCODE_F8)) Audio::Diagnose();
        if (Input::WasKeyPressed(SDL_SCANCODE_F6)) SceneSerializer::Save(m_world, "saves/scene.json");
        if (Input::WasKeyPressed(SDL_SCANCODE_F7) && SceneSerializer::Load(m_world, "saves/scene.json")) AfterSceneLoaded();

        // Sun: arrow keys move it around the sky (azimuth) and up/down (elevation).
        const float sunSpeed = 40.0f * dt;
        if (Input::IsKeyDown(SDL_SCANCODE_LEFT)) m_sunAzimuth -= sunSpeed;
        if (Input::IsKeyDown(SDL_SCANCODE_RIGHT)) m_sunAzimuth += sunSpeed;
        if (Input::IsKeyDown(SDL_SCANCODE_UP)) m_sunElevation = std::min(m_sunElevation + sunSpeed, 89.0f);
        if (Input::IsKeyDown(SDL_SCANCODE_DOWN)) m_sunElevation = std::max(m_sunElevation - sunSpeed, 2.0f);
        if (Input::IsKeyDown(SDL_SCANCODE_LEFT) || Input::IsKeyDown(SDL_SCANCODE_RIGHT) || Input::IsKeyDown(SDL_SCANCODE_UP) ||
            Input::IsKeyDown(SDL_SCANCODE_DOWN))
            AimSun();

        // Exposure: like a camera's aperture, applied before tone mapping.
        float& exposure = m_world.environment.exposure;
        if (Input::IsKeyDown(SDL_SCANCODE_MINUS)) exposure = std::max(exposure * (1.0f - dt), 0.05f);
        if (Input::IsKeyDown(SDL_SCANCODE_EQUALS)) exposure = std::min(exposure * (1.0f + dt), 20.0f);
        if (Input::WasKeyPressed(SDL_SCANCODE_F2)) PrintStats();

        if (m_animTest) RunAnimTest(dt);
        m_world.Update(dt);
        UpdateFootsteps();
        if (m_player.Valid()) {
            UpdateInteraction();
            if (m_player.Local().position.y < -25.0f) { // fell off the world: back to the start
                m_world.GetPhysics().Teleport(m_player, m_spawnPoint, glm::quat(1, 0, 0, 0));
                EMBER_INFO("Respawned");
            }
        }
        if (m_luaTest) {
            m_demoTimer += dt;
            if (m_demoTimer >= 1.0f) {
                m_demoTimer = 0.0f;
                if (Entity d = m_world.Find("Drone"))
                    EMBER_INFO("Lua test: drone at ({:.2f}, {:.2f}, {:.2f}), lift at y={:.2f}", d.Local().position.x,
                               d.Local().position.y, d.Local().position.z,
                               m_world.Find("Lift") ? m_world.Find("Lift").Local().position.y : 0.0f);
            }
        }
        if (m_demoWalk && m_player.Valid()) {
            auto& cc = m_player.Get<CharacterControllerComponent>();
            cc.moveVelocity = glm::normalize(glm::vec3(-5.0f, 0.0f, -4.0f) - glm::vec3(0.0f, 0.0f, 9.0f)) * 4.0f;
            m_demoTimer += dt;
            if (m_demoTimer >= 1.0f) {
                m_demoTimer = 0.0f;
                const auto& p = m_world.GetPhysics().Stats();
                int moved = 0;
                for (auto& [crate, start] : m_crateStart)
                    if (crate.Valid() && glm::length(crate.Local().position - start) > 0.3f) ++moved;
                EMBER_INFO("demo: player at ({:.2f}, {:.2f}, {:.2f}) onGround={} | {} bodies, {} awake, {} crates pushed",
                           m_player.Local().position.x, m_player.Local().position.y, m_player.Local().position.z,
                           cc.onGround, p.bodies, p.activeBodies, moved);
            }
        }

        // Done-test readout: average FPS in the stress scene every 3 seconds.
        if (m_scene == SceneId::Stress) {
            m_fpsAccum += dt;
            ++m_fpsFrames;
            if (m_fpsAccum >= 3.0) {
                EMBER_INFO("Stress test: {} entities at {:.0f} FPS average ({:.2f} ms/frame) - target 60+",
                           m_world.EntityCount(), m_fpsFrames / m_fpsAccum, 1000.0 * m_fpsAccum / m_fpsFrames);
                Profiler::Report();
                m_fpsAccum = 0.0;
                m_fpsFrames = 0;
            }
        }
    }

    void OnRender(float /*alpha*/) override {
        Renderer::BeginFrame();
        if (m_editor) m_editor->RenderScene();
        else m_world.Render(GetWindow().AspectRatio());
    }

    void PrintStats() {
        const auto& r = Renderer::Stats();
        const auto& a = Assets::Stats();
        EMBER_INFO("{:.0f} FPS | {} entities | submitted {}, culled {}, drawn {} in {} draw calls, {} tris, "
                   "{} material binds | assets: {} models, {} textures",
                   Fps(), m_world.EntityCount(), r.submitted, r.culled, r.instances, r.drawCalls, r.triangles,
                   r.materialBinds, a.modelsLoaded, a.texturesLoaded);
        const auto& p = m_world.GetPhysics().Stats();
        EMBER_INFO("Physics: {} bodies ({} awake), {} characters, step {:.2f} ms | audio: {} voices{}", p.bodies,
                   p.activeBodies, p.characters, p.stepMs, Audio::Stats().voices, Audio::Available() ? "" : " (no device)");
        Profiler::Report();
    }

private:
    World m_world;
    SceneId m_scene = SceneId::Showroom;
    std::string m_startScene;
    bool m_wireframe = false;
    bool m_culling = true;
    float m_sunAzimuth = 35.0f, m_sunElevation = 45.0f;

    // Walking scenes
    bool m_demoWalk = false;
    bool m_saveTest = false;
    bool m_luaTest = false;

    // Animation + particles (milestone 9)
    static constexpr float kWalkerYawOffset = 0.0f; // CesiumMan already faces -Z (Ember's forward); other models may need a turn
    float m_lastPhase = 0.0f;
    bool m_animTest = false, m_animTestDone = false;
    float m_animTestTime = 0.0f, m_logTimer = 0.0f, m_hipMotion = 0.0f;
    glm::quat m_lastHip{1, 0, 0, 0};
    bool m_haveHip = false;
    std::map<std::string, float> m_maxWeight;
    std::size_t m_maxParticles = 0;
    unsigned m_maxSkinned = 0;
    std::string m_testShot;
    bool m_takeShot = false, m_shotTaken = false;

    // Editor
    std::unique_ptr<Editor> m_editor;
    bool m_useEditor = true;
    bool m_editorTest = false;
    int m_testFrame = 0;
    std::string m_testBeforePlay;
    std::vector<std::pair<Entity, glm::vec3>> m_crateStart;
    float m_demoTimer = 0.0f;
    Entity m_player;
    glm::vec3 m_spawnPoint{0.0f};
    std::shared_ptr<Mesh> m_cube, m_ball;
    MaterialRef m_crateMat, m_ballMat;
    std::vector<Entity> m_thrown;
    std::vector<std::pair<Entity, glm::vec3>> m_pendingVelocity;
    double m_fpsAccum = 0.0;
    int m_fpsFrames = 0;
};

int main(int argc, char** argv) {
    try {
        ApplicationDesc desc;
        desc.window.title = "Ember Sandbox";
        Sandbox app(desc, argc, argv);
        return app.Run();
    } catch (const std::exception& e) {
        EMBER_ERROR("Fatal: {}", e.what());
        return 1;
    }
}
