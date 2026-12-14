# Ember: a 3D game engine from scratch

C++20 · OpenGL 4.1 core · SDL2 · GLM · CMake

| Milestone | Status | What it added |
| --- | --- | --- |
| 1. Foundation | done | Window + GL context, fixed-timestep loop, input, logging, shaders, meshes, fly camera |
| 2. Resources and textures | done | Textures (stb_image, sRGB, mipmaps, anisotropy), generational handles, asset cache, materials, embedded virtual file system, shader hot reload |
| 3. Model loading | done | glTF 2.0 (.gltf/.glb via cgltf), Transform, scene graph with parent/child nodes, alpha-masked and double-sided materials, metallic/roughness parameters, draw sorting by material |
| 4. Entity Component System | done | EnTT-based World/Entity API, Transform/Parent/MeshRenderer/Camera/Light/Script components, phase-ordered systems, C++ scripts (FlyCamera), GPU instancing, frustum culling, 8 point lights, CPU profiler |
| 5. Lighting and rendering | done | Metallic/roughness PBR (Cook-Torrance) with normal, occlusion and emissive maps, sun shadow map (4096², fitted + texel-snapped, PCF, alpha-tested casters), HDR buffer with ACES tone mapping and exposure, procedural sky that also lights the scene |
| 6. Physics | done | Jolt Physics: static/dynamic/kinematic rigid bodies with box, sphere, capsule and triangle-mesh colliders, raycasts, impulses, a capsule character controller (slopes, stairs, jumping, moving platforms, pushing), third-person camera that avoids walls |
| 7. Audio, scripting, scene files | done | miniaudio (2D/3D one-shots and looping emitters, listener on the camera), Lua 5.4 via sol2 (per-script environments, entity/vec3/input/physics/audio API, hot reload), JSON scene save/load with registrable components and scripts |
| 8. Editor | done | Dear ImGui with docking: viewport rendered to a texture, hierarchy (drag to re-parent), inspector for every component and material, ImGuizmo move/rotate/scale with snapping, click-to-select, asset browser with drag and drop, console, environment panel, undo/redo, play/stop that restores the scene |
| 9. Animation and particles | done | Skeletal animation from glTF (skins, up to 128 bones, GPU skinning in a uniform buffer), clips with cross-fades and 1D blend spaces kept in step, in-place root motion; a CPU particle system (rate, bursts, gravity, drag, size and colour over life, additive or sorted alpha blending, procedural fire/smoke/spark shapes, six presets); flickering lights |
| 10. Ship a game | done | **Fox & Embers**, a complete little game (title, HUD, pause/settings, win/lose, best time, music and sound); a bot that plays it start to finish; profiling (optional Tracy build); a packaged zip with icon, readme, credits and licences, tested as the real Windows .exe |

![Fox & Embers](docs/milestone10_title.png)

### Milestone 10: Fox & Embers

It's night in the old ruins and the fox's tail-flame is fading. Gather the 24 embers scattered across the island
(each feeds the flame), then bring them to the shrine and light it. Stepping stones over the void, a ledge you
need a crate to climb, a lift up a tower, and a courtyard patrolled by wardens. **To play: unzip
`FoxEmbers-1.0.zip` and run `FoxEmbers.exe`.** Everything (models, fonts, music) is inside the exe.

![Fox & Embers gameplay](docs/milestone10_gameplay.png)

The game lives in `games/foxembers` (one file, `src/main.cpp`, about 1,200 lines): it shows what a game on Ember
looks like - a level built in code, ECS components for embers and wardens, Lua for patrols and the lift, the
animated fox with a particle flame riding a bone of its tail, Dear ImGui for the HUD and menus, settings and the
best time saved to `%APPDATA%\Ember\FoxEmbers`, and a log there for bug reports.

Done-tests:
- `FoxEmbers.exe --playtest --fixed-step --no-render`: a bot plays the whole game with the real controls
  (autopilot direction, run, jump - pushing the crate and riding the lift) and wins: all 24 embers, shrine lit,
  in 1:25 of game time. It passes on the Linux build and on the packaged Windows exe (run under Wine).
- `FoxEmbers.exe --ledge-test --fixed-step --no-render`: with the crates removed, the high ledge is unreachable.
- `FoxEmbers.exe --profile`: logs a CPU profile every 5 s (F2 does the same in game). Game logic (physics,
  scripts, animation, particles, transforms) costs about 2 ms a frame; the rest is the GPU.

Profiling and fixes from playing it: the renderer now picks the 8 point lights nearest the camera (the far
braziers stopped stealing the fox's light), particle emitters ignore their entity's scale (a flame on a bone of
a model imported in centimetres used to shrink 100x), the shadow map is 2048 for this game, the torch was
tightened from 90 to 60 seconds after the bot finished with plenty to spare, and the ledge was raised to 2.4 m
when the 1.8 m jump plus step-up could reach 2.2. For a frame timeline, build with `-DEMBER_TRACY=ON` and connect
the [Tracy](https://github.com/wolfpld/tracy) profiler (v0.11) while the game runs: every `EMBER_PROFILE_SCOPE`
is a Tracy zone.

Package it (from Linux, after the Windows cross-build):

```bash
cmake --build build-win --target FoxEmbers
sh tools/package_foxembers.sh          # -> dist/FoxEmbers-1.0.zip (exe, README, CREDITS, licences)
python3 tools/gen_foxembers_audio.py   # regenerates the game's sounds and music
```


![Milestone 9: an animated fox in Sponza with burning braziers](docs/milestone9_sponza.png)

### Milestone 9: animation and particles

The walking player is now an animated **fox**: CharacterMovement feeds its speed into a blend space, so it eases
from idle (Survey) to Walk to Run as you speed up, with the gait cycles kept in step; dust puffs up from its feet
when it runs. Sponza has four **braziers** (fire, sparks and smoke particles plus a flickering light) and a
**CesiumMan** pacing the atrium, moved by `assets/scripts/patrol.lua` through the new Lua animation calls. The
playground (4) has a brazier and a walker too.

In the editor: **Create → Effects** adds a brazier or any particle preset (Fire, Smoke, Sparks, Dust, Magic,
Fountain); **Create → Player** is the fox. The Inspector has an **Animator** panel (clip, speed, loop, time scrub,
blend-space points and parameter, live clip weights) and a **Particle Emitter** panel (every setting, presets,
a Burst button). **Preview FX** in the viewport toolbar runs animations and particles while you edit.

```cpp
Entity fox = world.Instantiate(*Assets::LoadModel("assets/models/Fox.glb"));
auto& anim = fox.Get<AnimatorComponent>();
anim.Play("Run", 0.25f);                                     // cross-fade over 0.25 s
anim.blendSpace = {{"Survey", 0.0f}, {"Walk", 1.6f}, {"Run", 6.0f}};
anim.blendParameter = speed;  anim.UseBlendSpace();          // or let CharacterMovement do it

auto& fire = torch.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
fire.rate = 90.0f;
sparks.Get<ParticleEmitterComponent>().Burst(40);
```

Done-test: `EmberSandbox.exe --anim-test` (needs Sponza; falls back to the playground) stands the fox still, walks
it, runs it back and stops, logging clip weights and particle counts, then prints
`Anim test result: ... -> PASS` when the bones moved, Walk and Run each reached full weight and the braziers'
particles were drawn.

![Milestone 9: effects in the editor](docs/milestone9_editor.png)

![Milestone 8: the editor](docs/milestone8_editor.png)

### Milestone 8: building a level without code

The Sandbox now opens in the editor. A small level, start to finish:

1. **File → New scene** gives you a sun, a ground plane and an empty sky.
2. **Create → Physics Crate** a few times, **Create → Cube**, a **Point Light**, and **Create → Player**
   (a walking character with its own follow camera).
3. Click things in the Viewport (or the Hierarchy) to select them. **W / E / R** switch the gizmo between move,
   rotate and scale; hold **Ctrl** (or tick Snap) to snap. **F** frames the selection.
4. In the **Inspector**, change colours, roughness, light strength, rigid-body type, add components or a Lua
   script. Drag a texture from **Assets → Textures** onto a material slot, a model from **Assets → Models**
   into the Viewport, a `.lua` file onto an entity in the Hierarchy.
5. **Ctrl+S** saves to `saves/editor_scene.json` (File → Save as for another name). **Ctrl+Z / Ctrl+Y** undo/redo.
6. Press **Play**. The game runs in the Viewport: click it, then walk with WASD. Press **Stop** (or Esc) and
   everything snaps back to how you left it.

Fly the editor camera by holding the **right mouse button** in the Viewport and using **WASD / Q / E** (Shift
faster, wheel changes speed). **F12** hides the editor and plays full-screen; F12 again brings it back.
`--no-editor` starts the plain game as before. The panel layout is remembered in `editor_layout.ini`
(Window → Reset layout restores it).

Done-test: `EmberSandbox.exe --editor-test` builds a level through the editor's own commands (new scene, crates,
cube, ball, light, a glTF model, a player, duplicate + undo, save), plays it, stops, and prints
`stop restores the edited scene -> IDENTICAL (PASS)` and `saved level reloads -> PASS`.

![Milestone 7](docs/milestone7_playground.png)

Milestone 7 done-test: run `EmberSandbox.exe --save-test`. It builds the playground, saves it, loads it back and
saves again; the console prints `IDENTICAL (PASS)` when the two files match. The drone and the lift are then moved
only by Lua (`assets/scripts/drone.lua`, `lift.lua`), and the console prints their positions every second.
In normal play, **F6** saves the current scene to `saves/scene.json` and **F7** loads it back.

![Milestone 6: physics playground](docs/milestone6_playground.png)

Milestone 6 done-test: press **4** for the playground and walk into the pyramid, the tower or the wall: the
character shoves the 20 kg crates over. Left-click shoves whatever the red dot is on, **F** throws a ball, **R**
resets. Press **2** to walk through Sponza: the building itself is a mesh collider.

![Milestone 5: Sponza](docs/milestone5_sponza.png)

Milestone 5 done-test: press **2**. The sun shines through Sponza's open roof, the columns and arches cast
soft shadows on the floor, the warm point light glows in the middle of the atrium, and the curtains' and
stone's normal maps catch the light. Move the sun with the **arrow keys** and watch the shadows follow.

![Milestone 4: 10,000 entities](docs/milestone4_stress.png)

Milestone 4 done-test: press **3** for 10,000 entities (each with Transform, MeshRenderer, Spin and Wave
components). They render in 2 instanced draw calls; the console prints average FPS and a CPU profile
every 3 seconds. In a software renderer the engine's CPU work for all 10,000 is about 1.6 ms per frame.

![Milestone 3: Sponza](docs/milestone3_sponza.png)

Milestone 3 done-test: press **2** to load the Khronos Sponza atrium (262k triangles, 103 primitives,
25 textures) and fly through it. Press **1** for the showroom: a milk truck drives in a circle with its
wheels spinning as child nodes, and six ducks orbit the Damaged Helmet on a rotating pivot node.

## Build on Windows (Visual Studio 2022)

Requirements: Visual Studio 2022 with **Desktop development with C++** (it includes CMake), and Git.

```powershell
cd ember
cmake -S . -B build                  # first run downloads SDL2 + GLM (about a minute)
cmake --build build --config Debug
build\sandbox\Debug\Sandbox.exe
```

Or open the `ember` folder directly in Visual Studio (File → Open → Folder), pick **Sandbox.exe** as the
startup item and press F5. VS Code with the CMake Tools extension works the same way.

## Build on Linux / macOS

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/sandbox/Sandbox
```

Linux needs the usual X11/GL dev packages for SDL (`libx11-dev libxext-dev libgl1-mesa-dev`).

## Prebuilt / cross-compiled Windows .exe

`Sandbox.exe` is fully standalone: every file in `engine/assets` and `sandbox/assets` (shaders, textures, the
small glTF models) is baked in. Only Sponza (~50 MB) stays outside, in `samples/Sponza` next to the exe and the C++ runtime is statically linked, so
it only needs Windows' own DLLs. To produce it from Linux with MinGW-w64:

```bash
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

Files on disk next to the exe override the baked-in copies (`engine/shaders/lit.frag`, `assets/textures/...`),
so you can tweak shaders (then press F5) or swap textures without recompiling.

## Controls

In the editor: see the milestone 8 section above. The table below is for the game (press Play, or `--no-editor`).

| Input | Action |
| --- | --- |
| 1 / 2 / 3 / 4 | Showroom / Sponza (walk) / 10,000-entity stress test / physics playground (walk) |
| Hold right mouse, or Tab to toggle | Look around |
| Space | Jump (walking scenes) |
| Left click | Shove the object under the red dot (walking scenes) |
| F / R | Throw a ball / reset the scene (walking scenes) |
| W A S D | Move |
| Q / E | Down / up |
| Shift | Move faster |
| Mouse wheel | Change speed |
| F1 | Wireframe |
| F2 | Print frame stats and a CPU profile to the console |
| F3 | Toggle frustum culling |
| F4 | Toggle shadows |
| Arrow keys | Move the sun (left/right = around the sky, up/down = higher/lower) |
| - / = | Exposure down / up |
| F5 | Reload shaders (`engine/shaders`) and Lua scripts (`assets/scripts`) from next to the .exe |
| F6 / F7 | Save / load the scene (`saves/scene.json` next to the .exe) |
| F12 | Hide / show the editor |
| Esc | Quit (`--no-editor`) / stop playing (editor) |

## Command-line flags

`--frames N` quits after N frames · `--screenshot out.ppm` saves the last frame · `--hidden` · `--no-vsync` · `--scene sponza` · `--scene stress` · `--scene playground` · `--demo-walk` (automated push test) · `--save-test` (save/load round trip + Lua check) · `--no-editor` · `--editor-test` (builds, plays and restores a level via the editor) · `--anim-test` (animation + particles done-test) · `--test-shot out.ppm` (screenshot during `--anim-test`)

These make automated smoke tests possible: `Sandbox --frames 120 --screenshot test.ppm`.

## Layout

```
ember/
├── CMakeLists.txt          top-level build; fetches SDL2 + GLM
├── cmake/                  MinGW toolchain + asset-embedding script
├── external/glad/          OpenGL 4.1 core loader (generated)
├── engine/                 the engine, a static library
│   ├── include/ember/      public headers (include <ember/Ember.h>)
│   ├── src/
│   └── assets/shaders/     built-in lit shader, baked in as engine/shaders/...
├── editor/                 the editor (Dear ImGui + ImGuizmo), a static library
├── games/foxembers/        Fox & Embers: the shipped game (src, assets, icon, player README/CREDITS)
├── tools/                  game audio generator, packaging script
└── sandbox/                test game that links the engine
    ├── src/main.cpp
    └── assets/             textures, glTF models, audio, Lua scripts: baked into the .exe AND copied next to it
samples/Sponza/             large sample model, copied next to the exe if present (not baked in)
docs/ASSET_CREDITS.md       where the sample models come from and their licenses
```

## Engine API in one glance

```cpp
class MyGame : public ember::Application {
    using Application::Application;
    void OnInit() override;               // load assets
    void OnFixedUpdate(float dt) override; // 60 Hz gameplay / physics
    void OnUpdate(float dt) override;      // per-frame (camera, UI)
    void OnRender(float alpha) override;   // draw; alpha interpolates between ticks
};
```

## Engine API: entities, components, systems

```cpp
World world;

// Entities are IDs; components are plain structs.
Entity cam = world.CreateEntity("Camera");
cam.Add<CameraComponent>();
cam.AddScript<FlyCamera>(glm::vec3(0, 2, 8), -90.0f, -10.0f);   // C++ script

auto crate = Material::CreateLit("Crate");
crate->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
Entity box = world.CreateEntity("Box");
box.Local().position = {0, 1, 0};
box.Add<MeshRendererComponent>(std::shared_ptr<Mesh>(Mesh::Cube()), crate);

auto truck = Assets::LoadModel("assets/models/CesiumMilkTruck.glb");
Entity t = world.Instantiate(*truck, "Truck");                     // hierarchy -> entities
t.FindChild("Wheels").Add<SpinComponent>(glm::vec3(0, 1, 0), 4.0f);

// Your own component + system: runs over every entity that has both components.
struct SpinComponent { glm::vec3 axis; float speed; };
world.AddSystem(SystemPhase::Update, "Spin", [](World& w, float dt) {
    for (auto [e, t, spin] : w.View<TransformComponent, SpinComponent>().each())
        t.local.Rotate(spin.speed * dt, spin.axis);
});

// Each frame (the Sandbox shows where these go):
world.FixedUpdate(dt);  world.Update(dt);
Renderer::BeginFrame(clear);  world.Render(aspect);  // Application calls Renderer::EndFrame
```

Frame order: scripts → Update systems → LateUpdate systems → transforms → render (cull, sort by
material and mesh, one instanced draw per batch).

## Rendering in milestone 5

```cpp
// Sky, ambient, fog, exposure and shadows are per-World settings:
world.environment.skyZenith = {0.09f, 0.22f, 0.55f};
world.environment.exposure = 1.2f;
world.environment.shadowDistance = 40.0f;

// The sun is an entity: a directional light aimed by its rotation.
Entity sun = world.CreateEntity("Sun");
sun.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(-0.4f, -1.0f, -0.3f)), {0, 1, 0});
sun.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, {1.0f, 0.93f, 0.82f}, 3.2f});

// Materials take glTF's PBR inputs (glTF models fill these in automatically):
auto metal = Material::CreateLit("BrushedSteel");
metal->Set("u_Metallic", 1.0f);
metal->Set("u_Roughness", 0.35f);
metal->SetTexture("u_NormalMap", Assets::LoadTexture("assets/textures/brushed_n.png", {.srgb = false}));
```

Frame passes: shadow map → opaque PBR into a 16-bit float buffer → sky → ACES tone map to the screen.

## Physics in milestone 6

```cpp
// A falling crate: a mesh to draw and a body to simulate.
Entity crate = world.CreateEntity("Crate");
crate.Local().position = {0, 5, 0};
crate.Add<MeshRendererComponent>(cubeMesh, crateMat);
crate.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box({0.5f, 0.5f, 0.5f}), 20.0f));

// Static ground, and a whole level as a triangle-mesh collider.
ground.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box({40, 0.5f, 40})));
world.GetPhysics().AddMeshColliders(world.Instantiate(*levelModel));

// A playable character with a third-person camera.
Entity player = world.CreateEntity("Player");
player.Add<CharacterControllerComponent>();
player.AddScript<CharacterMovement>();
camera.AddScript<ThirdPersonCamera>(player);

// Queries and forces.
if (auto hit = world.GetPhysics().Raycast(origin, direction, 50.0f))
    world.GetPhysics().AddImpulse(hit->entity, direction * 150.0f, hit->point);
```

Physics steps on the fixed 60 Hz tick inside `World::FixedUpdate`, after scripts and FixedUpdate systems.

## Audio, Lua and scene files in milestone 7

```cpp
// Sound
Audio::Play("assets/audio/jump.wav", 0.5f);                       // 2D
Audio::PlayAt("assets/audio/thud.wav", hitPoint);                 // 3D
fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.9f, true); // looping 3D emitter

// Lua: behaviour in a file you can edit while the game runs (F5 reloads)
auto& s = drone.AddScript<LuaScript>("assets/scripts/drone.lua");
s.properties["radius"] = 7.0;                                     // self.radius in Lua

// Scene files
SceneSerializer::RegisterComponent<SpinComponent>("Spin", saveFn, loadFn); // your own components
SceneSerializer::Save(world, "saves/level1.json");
SceneSerializer::Load(world, "saves/level1.json");
```

The whole Lua API is in [docs/LUA_API.md](docs/LUA_API.md).

## Ember Realms (in progress)

An online open-world game: explore a cosy world from a high three-quarter camera, and fight turn-based
tactics battles inside bubbles that other players can walk into and join. Design and roadmap: the
"Ember Realms - Game Design & Roadmap" doc. Code in `games/realms`: `shared/` (protocol, movement, zone
layout), `server/` (RealmsServer, headless), `bots/` (RealmsBots, load test), `client/` (Realms).

![Ember Realms milestone 4](docs/realms_m4.png)

**Milestone 1 (done): the online walkaround.** An authoritative 30 Hz server, ENet over UDP, client-side
prediction with server reconciliation, other players interpolated 100 ms behind, interest management
(70 m), name tags and chat, KayKit characters and a hex-tile town. Measured with 49 bots plus one client:
the server ticks in about 1 ms (of a 33 ms budget) and sends about 9 KB/s to each player; the client's
prediction needed no corrections over a 40 s run; the Windows server, client and bots work too.

**Milestone 2 (done): the look.** A 30 x 28 hex valley (240 x 195 m) generated from a seed, identical on
server and clients: the town of Hearthmoor around a well, the Willowrun river meandering north to south
with a bridge, roads routed from town by cheapest path with KayKit road tiles picked and rotated by their
edge masks, the Thornwood forest and its camp, the Old Keep ruins (KayKit Dungeon pieces), Goldfield Farms,
the Mirrormere lake and the Greyspire Hills around the edge. A warm late-afternoon light, a rim light on
characters (`u_RimColor` in the lit shader), torches with fire, flickering light and crackle, chimney
smoke, fireflies and falling leaves, synthesised ambience per area plus town music
(`tools/gen_realms_audio.py`), a minimap (M) and a banner when you enter an area. Bots now walk hex
paths (`Zone::FindPath`) all over the valley; with 49 of them spread out each player receives about
5 KB/s.

![Ember Realms areas](docs/realms_m2_areas.png)

![Battle screen themes](docs/realms_m3_arenas.png)

**Milestone 4 (done): tactics battles.** The fight on the battle screen is now turn-based, with the rules
in `shared/Battle.h` used by the server (which decides everything), the client (previews) and the bots:

- **Turns by speed:** every unit's charge grows by its Speed until one reaches 100 (the bar along the top
  shows who acts next). Holding back your move or action brings your next turn sooner.
- **A turn:** one Move (blue tiles: up to Move tiles, climbing up to Jump height steps) and one Act
  (attack a red-marked enemy, or drink one of two potions), in either order, then choose which way to
  face (point and click, or Space to face the nearest enemy); 30 s per turn.
- **Stats:** Health Points, Physical Attack, Magic Attack, Physical Defense, Magic Defense, Speed (plus
  Move, Jump and Reach by class). Mages (heroes and skeletons) strike with Magic Attack against Magic
  Defense; everyone else with Physical Attack against Physical Defense. The login screen shows every
  class's starting stats.
- **Damage:** attack minus half the matching defense, +10% per height step above the target, +15% from
  the side, +25% from behind.
- **Line of fire:** arrows and spells need a clear straight line (`rules::ClearShot`): rock pillars and
  the trees, walls and houses standing on the field (`BattleField::Obstacle`) stop them. Water doesn't.
- **Classes:** Knight (tough), Barbarian (hits hardest), Mage (strikes 4 tiles away), Rogue (fast, agile),
  Archer (crossbow, 6 tiles; the hooded KayKit rogue);
  skeleton Warriors, Minions, Rogues and Mages fight with `rules::Choose`, the same simple fighter the
  bots and the autopilot use for heroes.
- **Joining:** walk into the bubble and you take the nearest free tile and enter the turn order at zero
  charge. A battle holds 5 heroes; the bubble keeps any more out. A party that falls wakes up in town;
  the skeletons keep the field.
- **Escaping:** a hero standing on the rim of the field (green tiles) can step out of the battle on
  their turn (R); they earn nothing, and the fight goes on without them.
- **Growth:** every skeleton felled is worth experience (camps further from town are level 2 to 5:
  tougher, worth more), shared by the heroes who stayed. Level n needs 50 x n experience; each level
  gives +5 health and one stat point for Vitality (+12 HP), Strength (+3 Physical Attack), Intellect
  (+3 Magic Attack), Guard (+2 Physical Defense), Spirit (+2 Magic Defense) or Speed (+1), spent on the
  character sheet (C). The server keeps characters by name and class in `realms_characters.txt` until
  accounts arrive (milestone 7).

- **Loot and gear:** every skeleton felled has a 75% chance to drop gold (shared evenly), an 18% chance
  of a common item and a 4% chance of an uncommon one (to one of the heroes, at random). Twenty-one items in
  three slots (Weapon, Armor, Charm) add to the attacks, the defenses, HP or Speed; the bag holds 24, and items can be
  sold for gold. The character window (C or I) shows where every stat comes from (class, level, points,
  gear), the stat points, the equipment and the bag. Gold and gear are saved with the level.
- **View:** Q / E or a right-button drag turn the camera, in the world (the movement keys follow the
  screen) and on the battle screen. Your own character is drawn between its 30-a-second movement steps,
  which removes the shake it had while walking.

![Character window](docs/realms_m4_character.png)

The open world is drawn without the tiles' honeycomb: plain grass is one mesh instead of a tile each,
and the bevelled rims of the road and river tiles are covered (`client/Ground.h`), on the battle screen's
surroundings too.

![Seamless world](docs/realms_m4_world.png)

In 300 simulated fights per case a lone level-1 hero wins nearly always against 2 level-1 skeletons,
84-100% against 3 and 25-73% against 4 (by class); at level 5 it wins 93-99% against 4. With 49 bots fighting alongside a player the
server ticks in about 1.2 ms.

**Milestone 3 (done): monsters and bubbles, and the battle screen.** Twelve camps of KayKit skeletons
(Warrior, Minion, Rogue, Mage, weapons on their hand slots) roam the wilds in groups of 2 to 4, run by the
server: they wander near home, chase players within 7 m and give up 22 m from home. Touching one opens a
battle bubble 24 m across in the shared world: everyone inside is locked (`MoveState::locked`, honoured by
the shared `StepMove`, so prediction agrees) and anyone who walks in joins at once. The fighters' screens
swirl into a separate battle screen (`client/Arena.h`, its own `World`): a 24 x 24 tactics battleground of
one-metre tiles with 0.5 m height steps and rock pillars (`BattleField`, generated identically on server
and clients from the bubble's centre and id) rising out of the ground, heroes and skeletons lined up on
opposite sides, a diagonal FFT-style camera (Q/E turns it a quarter, the wheel zooms), battle music, and
surroundings themed on where the fight began: meadow, forest, ruins, shore (real water cuts into the
field where the world has it), highland, town or farm. Outside, other players see a dome of glowing ribs
over the fighters. Groups respawn 40 s after they are beaten. With 49 bots wandering into fights the server
ticks in about 1 ms.

```bash
./build/games/realms/RealmsServer                     # terminal 1
./build/games/realms/RealmsBots --count 49            # terminal 2 (optional)
./build/games/realms/Realms                           # the game: Enter the realm at 127.0.0.1
./build/games/realms/Realms --hunt                     # autopilot that picks fights and plays them (tests)
./build/games/realms/Realms --pick-test                # the same, fighting through tile clicks
./build/games/realms/Realms --view-arena ruins          # no server: the battle screen as it looks there
./build/games/realms/Realms --view ruins              # no server: look at an area (town, river, forest, ruins, farms, lake, wide)
sh tools/package_realms.sh                            # -> dist/EmberRealms-M4.zip (Windows)
```

## What's next

All ten milestones are done. Natural next steps: gamepad support, a Vulkan or Direct3D 12 renderer behind the
same `Renderer` interface, GPU timer queries in the profiler, sorted transparency for glass and water, an
in-editor level for Fox & Embers instead of a level built in code, and a second game.
