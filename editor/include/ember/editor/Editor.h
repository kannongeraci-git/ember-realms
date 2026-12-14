#pragma once
// Ember's in-engine editor (Dear ImGui + ImGuizmo).
//
// Panels: Viewport (the scene, with move/rotate/scale gizmos and click-to-select),
// Hierarchy (tree; drag to re-parent; right-click to create/duplicate/delete), Inspector
// (every component, materials, Lua properties, your own registered components), Assets
// (models, textures, scripts, audio, scenes; drag them onto things), Console (the log).
//
// Play runs the game inside the viewport; Stop restores the scene exactly as it was before
// Play (it is saved to JSON and reloaded). Undo/redo works the same way.
//
// Host integration (see sandbox/src/main.cpp):
//   OnEvent       -> editor.ProcessEvent(e)
//   OnFixedUpdate -> if (editor.SimulationRunning()) world.FixedUpdate(dt)
//   OnUpdate      -> editor.BeginFrame(dt); run the game if SimulationRunning(), else
//                    world.RefreshTransforms(); then editor.DrawUi()
//   OnRender      -> Renderer::BeginFrame(); editor.RenderScene()
//   OnPostRender  -> editor.EndFrame()

#include <ember/World.h>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

union SDL_Event;

namespace ember {

class Application;

class Editor {
public:
    Editor(Application& app, World& world);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    void ProcessEvent(const SDL_Event& event);
    void BeginFrame(float dt);
    void DrawUi();
    void RenderScene(); // between Renderer::BeginFrame and Renderer::EndFrame
    void EndFrame();    // draws the UI on top of everything

    bool Enabled() const { return m_enabled; }
    void SetEnabled(bool enabled);
    bool Playing() const { return m_playing; }
    void Play();
    void Stop();
    // True when the game should simulate (editor hidden, or playing inside it).
    bool SimulationRunning() const { return !m_enabled || m_playing; }
    // While editing (not playing): refresh transforms, and if "Preview effects" is on, run
    // animation and particles so you see them as you build. The host calls this instead of World::Update.
    void UpdateEditMode(float dt);
    bool previewEffects = true;

    // Host hooks
    struct SceneEntry {
        std::string name;
        std::function<void()> load;
    };
    std::vector<SceneEntry> scenes;       // listed under File > Example scenes
    std::function<void()> onSceneChanged; // after Stop, Undo, Open...: re-find your entity references

    // Called by the host after it replaces the world's contents itself (e.g. scene hotkeys).
    void OnExternalSceneLoad();

    // Scripting/automation helpers (also used by the UI)
    Entity Selected() const { return m_selected; }
    void Select(Entity e) { m_selected = e; }
    Entity Create(const std::string& kind); // "Empty", "Cube", "Sphere", "Plane", "Capsule", "Crate", "Ball",
                                            // "Point Light", "Sun", "Camera", "Player"
    void PlaceEditorCamera(glm::vec3 position, float yawDegrees, float pitchDegrees);
    void PushUndo();
    void Undo();
    void Redo();
    void DeleteSelected();
    void DuplicateSelected();
    void NewScene();
    void SaveScene(const std::string& path);
    void OpenScene(const std::string& path);
    Entity InstantiateModel(const std::string& path, glm::vec3 position);

private:
    // panels
    void DrawMenuBar();
    void DrawViewport();
    void DrawHierarchy();
    void DrawHierarchyNode(Entity e);
    void DrawInspector();
    void DrawAssets();
    void DrawConsole();
    void DrawEnvironment();
    void SetupDefaultLayout(unsigned dockspace);

    // viewport helpers
    void UpdateEditorCamera(float dt);
    glm::mat4 EditorView() const;
    glm::mat4 EditorProjection() const;
    Entity PickAt(glm::vec2 viewportPixel);
    void DrawSelectionBox(const glm::mat4& viewProj);
    void FocusSelection();
    glm::vec3 SpawnPoint() const;

    // commands
    void Reparent(Entity child, Entity newParent);
    void Restore(const nlohmann::json& scene, int selectionIndex);
    int SelectionIndex();
    Entity EntityAtIndex(int index);

    Application& m_app;
    World& m_world;
    bool m_enabled = true;
    bool m_playing = false;
    bool m_imguiReady = false;
    bool m_layoutBuilt = false;
    nlohmann::json m_playSnapshot;
    int m_playSelection = -1;

    Entity m_selected;
    std::string m_scenePath = "saves/editor_scene.json";
    char m_hierarchyFilter[64] = {};

    // undo / redo: whole-scene snapshots
    struct Snapshot {
        nlohmann::json scene;
        int selection = -1;
    };
    std::deque<Snapshot> m_undo, m_redo;

    // viewport
    glm::vec2 m_viewportPos{0.0f}, m_viewportSize{1280.0f, 720.0f};
    bool m_viewportHovered = false, m_viewportFocused = false;
    int m_gizmoOperation = 0; // 0 translate, 1 rotate, 2 scale
    bool m_gizmoLocal = false;
    bool m_snap = false;
    bool m_gizmoWasUsing = false;

    // editor camera
    glm::vec3 m_camPos{0.0f, 6.0f, 16.0f};
    float m_camYaw = -90.0f, m_camPitch = -20.0f, m_camSpeed = 6.0f;
    bool m_camLooking = false;

    // panels
    bool m_showHierarchy = true, m_showInspector = true, m_showAssets = true, m_showConsole = true, m_showEnvironment = true;
    bool m_showDemo = false;
    int m_assetTab = 0;
    std::vector<std::pair<int, std::string>> m_log; // level, text
    bool m_logScrollToBottom = true;

    // inspector state
    entt::entity m_eulerEntity = entt::null;
    glm::vec3 m_euler{0.0f};
    glm::quat m_eulerSource{1, 0, 0, 0};
    std::string m_saveAsPath;
};

} // namespace ember
