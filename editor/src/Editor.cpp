#include "ember/editor/Editor.h"

#include <ember/Ember.h>
#include <ember/Animation.h>
#include <ember/Particles.h>

#include <SDL.h>
#include <glad/gl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>
#include <imgui_internal.h> // DockBuilder
#include <imgui_stdlib.h>   // InputText(std::string*)
#include <ImGuizmo.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>

namespace ember {

using json = nlohmann::json;

namespace {

constexpr std::size_t kMaxUndo = 64;
constexpr const char* kAssetPayload = "EMBER_ASSET";
constexpr const char* kEntityPayload = "EMBER_ENTITY";

std::string g_iniPath; // ImGui keeps a pointer to this

// Entities in the same order the scene serializer writes them (roots by creation, then depth-first).
// Used to find "the same" entity again after a scene is reloaded (undo, stop).
void CollectOrdered(World& world, std::vector<Entity>& out) {
    std::vector<Entity> roots;
    for (auto [e, n] : world.Registry().view<NameComponent>(entt::exclude<ParentComponent>).each())
        roots.emplace_back(e, &world);
    std::sort(roots.begin(), roots.end(), [](const Entity& a, const Entity& b) {
        return a.Get<NameComponent>().creationIndex < b.Get<NameComponent>().creationIndex;
    });
    auto walk = [&](auto& self, Entity e) -> void {
        out.push_back(e);
        for (Entity c : e.Children()) self(self, c);
    };
    for (Entity r : roots) walk(walk, r);
}

std::vector<Entity> SortedRoots(World& world) {
    std::vector<Entity> roots;
    for (auto [e, n] : world.Registry().view<NameComponent>(entt::exclude<ParentComponent>).each())
        roots.emplace_back(e, &world);
    std::sort(roots.begin(), roots.end(), [](const Entity& a, const Entity& b) {
        return a.Get<NameComponent>().creationIndex < b.Get<NameComponent>().creationIndex;
    });
    return roots;
}

bool IsAncestor(Entity maybeAncestor, Entity e) {
    for (Entity p = e.Parent(); p.Valid(); p = p.Parent())
        if (p == maybeAncestor) return true;
    return false;
}

std::string Extension(const std::string& path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

std::string FileName(const std::string& path) {
    auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Little helper: did the user just start interacting with the last widget? (take an undo snapshot)
bool Activated() { return ImGui::IsItemActivated(); }

void ApplyStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowRounding = 4.0f;
    s.FrameRounding = 3.0f;
    s.GrabRounding = 3.0f;
    s.TabRounding = 3.0f;
    s.WindowBorderSize = 1.0f;
    s.FramePadding = ImVec2(6, 4);
    s.ItemSpacing = ImVec2(8, 5);
    ImVec4* c = s.Colors;
    const ImVec4 accent(0.95f, 0.45f, 0.12f, 1.0f); // ember orange
    c[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.0f);
    c[ImGuiCol_ChildBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.18f, 0.18f, 0.20f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.24f, 0.24f, 0.27f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.16f, 0.16f, 0.18f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.22f, 0.22f, 0.25f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.30f, 0.30f, 0.34f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.55f);
    c[ImGuiCol_Button] = ImVec4(0.22f, 0.22f, 0.25f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.32f, 0.32f, 0.36f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(accent.x, accent.y, accent.z, 0.8f);
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accent;
    c[ImGuiCol_Tab] = ImVec4(0.16f, 0.16f, 0.18f, 1.0f);
    c[ImGuiCol_TabSelected] = ImVec4(0.24f, 0.24f, 0.27f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.32f, 0.32f, 0.36f, 1.0f);
    c[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.6f);
}

// Generic JSON editor for components registered with SceneSerializer. Returns true if changed.
bool EditJson(const char* label, json& j) {
    bool changed = false;
    ImGui::PushID(label);
    if (j.is_boolean()) {
        bool v = j.get<bool>();
        if (ImGui::Checkbox(label, &v)) { j = v; changed = true; }
    } else if (j.is_number()) {
        float v = j.get<float>();
        if (ImGui::DragFloat(label, &v, 0.05f)) { j = v; changed = true; }
    } else if (j.is_string()) {
        std::string v = j.get<std::string>();
        if (ImGui::InputText(label, &v)) { j = v; changed = true; }
    } else if (j.is_array() && j.size() >= 2 && j.size() <= 4 &&
               std::all_of(j.begin(), j.end(), [](const json& x) { return x.is_number(); })) {
        float v[4] = {};
        for (std::size_t i = 0; i < j.size(); ++i) v[i] = j[i].get<float>();
        const bool edited = j.size() == 2 ? ImGui::DragFloat2(label, v, 0.05f)
                          : j.size() == 3 ? ImGui::DragFloat3(label, v, 0.05f)
                                          : ImGui::DragFloat4(label, v, 0.05f);
        if (edited) {
            for (std::size_t i = 0; i < j.size(); ++i) j[i] = v[i];
            changed = true;
        }
    } else if (j.is_object()) {
        if (ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_DefaultOpen)) {
            for (auto& [k, v] : j.items()) changed |= EditJson(k.c_str(), v);
            ImGui::TreePop();
        }
    } else {
        ImGui::TextDisabled("%s: (not editable)", label);
    }
    ImGui::PopID();
    return changed;
}

} // namespace

// ==========================================================================================
// Lifetime
// ==========================================================================================
Editor::Editor(Application& app, World& world) : m_app(app), m_world(world) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    g_iniPath = (fs::ExecutableDir() / "editor_layout.ini").string();
    io.IniFilename = g_iniPath.c_str();
    ApplyStyle();

    ImGui_ImplSDL2_InitForOpenGL(app.GetWindow().Native(), app.GetWindow().GLContext());
    ImGui_ImplOpenGL3_Init("#version 410");
    m_imguiReady = true;

    SetLogListener([this](LogLevel level, std::string_view text) {
        m_log.emplace_back(int(level), std::string(text));
        if (m_log.size() > 2000) m_log.erase(m_log.begin(), m_log.begin() + 500);
        m_logScrollToBottom = true;
    });
    SetEnabled(true);
}

Editor::~Editor() {
    SetLogListener({});
    if (m_imguiReady) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
}

void Editor::SetEnabled(bool enabled) {
    m_enabled = enabled;
    Renderer::SetOutputToTexture(enabled);
    m_app.SetRendererFollowsWindow(!enabled);
    m_app.SetQuitOnEscape(!enabled);
    if (!enabled) {
        Renderer::Resize(m_app.GetWindow().Width(), m_app.GetWindow().Height());
        Input::SetBlocked(false, false);
    } else {
        Renderer::Resize(int(m_viewportSize.x), int(m_viewportSize.y));
    }
}

void Editor::ProcessEvent(const SDL_Event& e) {
    if (m_enabled) ImGui_ImplSDL2_ProcessEvent(&e);
}

// ==========================================================================================
// Frame
// ==========================================================================================
void Editor::BeginFrame(float dt) {
    if (!m_enabled) return;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    // Who gets the keyboard and mouse this frame: the UI, the editor camera or the game?
    const ImGuiIO& io = ImGui::GetIO();
    const bool relative = Input::IsRelativeMouse();
    const bool keyboardBlocked = io.WantTextInput || (m_playing && !m_viewportFocused && !relative);
    const bool mouseBlocked = !(m_viewportHovered || relative || m_camLooking);
    Input::SetBlocked(keyboardBlocked, mouseBlocked);
    ImGui::GetIO().ConfigFlags = relative ? (io.ConfigFlags | ImGuiConfigFlags_NoMouse)
                                          : (io.ConfigFlags & ~ImGuiConfigFlags_NoMouse);

    if (!m_playing) UpdateEditorCamera(dt);

    // Shortcuts (when not typing)
    if (!io.WantTextInput) {
        const bool ctrl = io.KeyCtrl;
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && !m_playing) SaveScene(m_scenePath);
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) && !m_playing) Undo();
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false) && !m_playing) Redo();
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && !m_playing) DuplicateSelected();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !m_playing) DeleteSelected();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            if (m_playing) Stop();
            else m_selected = {};
        }
        if (!m_playing && !m_camLooking && (m_viewportHovered || m_viewportFocused)) {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) m_gizmoOperation = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) m_gizmoOperation = 1;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) m_gizmoOperation = 2;
            if (ImGui::IsKeyPressed(ImGuiKey_F, false)) FocusSelection();
        }
    }
}

void Editor::DrawUi() {
    if (!m_enabled) return;
    if (m_selected && !m_selected.Valid()) m_selected = {};

    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
    if (!m_layoutBuilt) {
        m_layoutBuilt = true;
        if (!ImGui::DockBuilderGetNode(dockspace) || ImGui::DockBuilderGetNode(dockspace)->IsLeafNode())
            SetupDefaultLayout(dockspace);
    }

    DrawMenuBar();
    DrawViewport();
    if (m_showHierarchy) DrawHierarchy();
    if (m_showInspector) DrawInspector();
    if (m_showEnvironment) DrawEnvironment();
    if (m_showAssets) DrawAssets();
    if (m_showConsole) DrawConsole();
    if (m_showDemo) ImGui::ShowDemoWindow(&m_showDemo);
}

void Editor::RenderScene() {
    if (!m_enabled) {
        const Window& w = m_app.GetWindow();
        m_world.Render(w.AspectRatio());
        return;
    }
    const float aspect = m_viewportSize.y > 0 ? m_viewportSize.x / m_viewportSize.y : 1.0f;
    glm::mat4 view, proj;
    glm::vec3 pos;
    if (m_playing && m_world.CameraMatrices(aspect, view, proj, pos)) m_world.RenderWithCamera(view, proj, pos);
    else m_world.RenderWithCamera(EditorView(), EditorProjection(), m_camPos);
}

void Editor::UpdateEditMode(float dt) {
    if (previewEffects) m_world.UpdateEffects(dt);
    else m_world.RefreshTransforms();
}

void Editor::EndFrame() {
    if (!m_enabled) return;
    ImGui::Render();
    const Window& w = m_app.GetWindow();
    glViewport(0, 0, w.Width(), w.Height());
    glClearColor(0.08f, 0.08f, 0.09f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

void Editor::SetupDefaultLayout(unsigned dockspaceId) {
    const ImGuiID dockspace = dockspaceId;
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID center = dockspace;
    ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.26f, nullptr, &center);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, nullptr, &center);
    ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.32f, nullptr, &right);
    ImGui::DockBuilderDockWindow("Hierarchy", left);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderDockWindow("Environment", rightBottom);
    ImGui::DockBuilderDockWindow("Assets", bottom);
    ImGui::DockBuilderDockWindow("Console", bottom);
    ImGui::DockBuilderDockWindow("Viewport", center);
    ImGui::DockBuilderFinish(dockspace);
}

// ==========================================================================================
// Menu bar
// ==========================================================================================
void Editor::DrawMenuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    const bool editing = !m_playing;

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New scene", nullptr, false, editing)) NewScene();
        if (ImGui::BeginMenu("Open", editing)) {
            auto files = fs::List("saves/");
            for (const auto& f : fs::List("assets/scenes/")) files.push_back(f);
            int shown = 0;
            for (const auto& f : files)
                if (Extension(f) == "json") {
                    ++shown;
                    if (ImGui::MenuItem(f.c_str())) OpenScene(f);
                }
            if (shown == 0) ImGui::TextDisabled("No scenes in saves/ yet");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Example scenes", editing)) {
            for (auto& s : scenes)
                if (ImGui::MenuItem(s.name.c_str())) {
                    PushUndo();
                    s.load();
                    OnExternalSceneLoad();
                }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save", "Ctrl+S", false, editing)) SaveScene(m_scenePath);
        if (ImGui::BeginMenu("Save as", editing)) {
            if (m_saveAsPath.empty()) m_saveAsPath = m_scenePath;
            ImGui::SetNextItemWidth(280.0f);
            ImGui::InputText("##path", &m_saveAsPath);
            ImGui::SameLine();
            if (ImGui::Button("Save")) {
                SaveScene(m_saveAsPath);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) m_app.Quit();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, editing && !m_undo.empty())) Undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, editing && !m_redo.empty())) Redo();
        ImGui::Separator();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, editing && m_selected.Valid())) DuplicateSelected();
        if (ImGui::MenuItem("Delete", "Del", false, editing && m_selected.Valid())) DeleteSelected();
        if (ImGui::MenuItem("Focus selection", "F", false, m_selected.Valid())) FocusSelection();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Create", editing)) {
        for (const char* kind : {"Empty", "Cube", "Sphere", "Plane", "Capsule"})
            if (ImGui::MenuItem(kind)) m_selected = Create(kind);
        ImGui::Separator();
        for (const char* kind : {"Crate", "Ball"})
            if (ImGui::MenuItem(std::format("Physics {}", kind).c_str())) m_selected = Create(kind);
        ImGui::Separator();
        for (const char* kind : {"Point Light", "Sun", "Camera", "Player"})
            if (ImGui::MenuItem(kind)) m_selected = Create(kind);
        ImGui::Separator();
        if (ImGui::BeginMenu("Effects")) {
            if (ImGui::MenuItem("Brazier (fire, smoke, sparks, light)")) m_selected = Create("Brazier");
            ImGui::Separator();
            for (const std::string& preset : ParticlePresetNames())
                if (ImGui::MenuItem(preset.c_str())) m_selected = Create("fx:" + preset);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Window")) {
        ImGui::MenuItem("Hierarchy", nullptr, &m_showHierarchy);
        ImGui::MenuItem("Inspector", nullptr, &m_showInspector);
        ImGui::MenuItem("Environment", nullptr, &m_showEnvironment);
        ImGui::MenuItem("Assets", nullptr, &m_showAssets);
        ImGui::MenuItem("Console", nullptr, &m_showConsole);
        ImGui::Separator();
        if (ImGui::MenuItem("Reset layout")) m_layoutBuilt = false, SetupDefaultLayout(ImGui::GetID("DockSpace"));
        ImGui::MenuItem("ImGui demo", nullptr, &m_showDemo);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        ImGui::TextUnformatted("Viewport: hold right mouse + WASD/QE to fly, wheel = speed");
        ImGui::TextUnformatted("Click to select (Ctrl+click selects a part of a model)");
        ImGui::TextUnformatted("W / E / R = move / rotate / scale, F = focus, Ctrl = snap");
        ImGui::TextUnformatted("Drag assets onto the viewport, the hierarchy or inspector fields");
        ImGui::TextUnformatted("Play runs the game here; Stop restores the scene");
        ImGui::TextUnformatted("F12 hides the editor (full-screen game)");
        ImGui::EndMenu();
    }

    // Play / Stop in the middle
    const float playWidth = 90.0f;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * 0.5f - playWidth * 0.5f);
    if (!m_playing) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.22f, 1.0f));
        if (ImGui::Button("  Play  ", ImVec2(playWidth, 0))) Play();
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.2f, 0.18f, 1.0f));
        if (ImGui::Button("  Stop  ", ImVec2(playWidth, 0))) Stop();
    }
    ImGui::PopStyleColor();

    // Status on the right
    const std::string status = std::format("{}  |  {} entities  |  {:.0f} FPS", m_playing ? "PLAYING" : "Editing",
                                           m_world.EntityCount(), m_app.Fps());
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::CalcTextSize(status.c_str()).x - 16.0f);
    ImGui::TextDisabled("%s", status.c_str());
    ImGui::EndMainMenuBar();
}

// ==========================================================================================
// Viewport
// ==========================================================================================
glm::mat4 Editor::EditorView() const {
    const float y = glm::radians(m_camYaw), p = glm::radians(m_camPitch);
    const glm::vec3 fwd{std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)};
    return glm::lookAt(m_camPos, m_camPos + fwd, glm::vec3(0, 1, 0));
}

glm::mat4 Editor::EditorProjection() const {
    const float aspect = m_viewportSize.y > 0 ? m_viewportSize.x / m_viewportSize.y : 1.0f;
    return glm::perspective(glm::radians(60.0f), aspect, 0.05f, 1000.0f);
}

void Editor::PlaceEditorCamera(glm::vec3 position, float yaw, float pitch) {
    m_camPos = position;
    m_camYaw = yaw;
    m_camPitch = pitch;
}

void Editor::UpdateEditorCamera(float dt) {
    const bool rmb = Input::IsMouseDown(MouseButton::Right);
    if (!m_camLooking && rmb && m_viewportHovered) m_camLooking = true;
    if (m_camLooking && !rmb) m_camLooking = false;
    if (m_camLooking != Input::IsRelativeMouse()) Input::SetRelativeMouse(m_camLooking);

    if (m_camLooking) {
        const glm::vec2 d = Input::MouseDelta();
        m_camYaw += d.x * 0.12f;
        m_camPitch = std::clamp(m_camPitch - d.y * 0.12f, -89.0f, 89.0f);
        if (float wheel = Input::ScrollDelta(); wheel != 0.0f)
            m_camSpeed = std::clamp(m_camSpeed * (wheel > 0 ? 1.25f : 0.8f), 0.5f, 200.0f);

        const float y = glm::radians(m_camYaw), p = glm::radians(m_camPitch);
        const glm::vec3 fwd{std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)};
        const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0, 1, 0)));
        glm::vec3 move(0.0f);
        if (Input::IsKeyDown(SDL_SCANCODE_W)) move += fwd;
        if (Input::IsKeyDown(SDL_SCANCODE_S)) move -= fwd;
        if (Input::IsKeyDown(SDL_SCANCODE_D)) move += right;
        if (Input::IsKeyDown(SDL_SCANCODE_A)) move -= right;
        if (Input::IsKeyDown(SDL_SCANCODE_E)) move.y += 1.0f;
        if (Input::IsKeyDown(SDL_SCANCODE_Q)) move.y -= 1.0f;
        if (glm::dot(move, move) > 0.0f)
            m_camPos += glm::normalize(move) * m_camSpeed * (Input::IsKeyDown(SDL_SCANCODE_LSHIFT) ? 3.0f : 1.0f) * dt;
    } else if (m_viewportHovered) {
        // Wheel without right mouse: dolly forward / back
        if (float wheel = Input::ScrollDelta(); wheel != 0.0f) {
            const float y = glm::radians(m_camYaw), p = glm::radians(m_camPitch);
            m_camPos += glm::vec3(std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)) * wheel * 1.5f;
        }
    }
}

glm::vec3 Editor::SpawnPoint() const {
    const float y = glm::radians(m_camYaw), p = glm::radians(m_camPitch);
    const glm::vec3 fwd{std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)};
    // Where the view ray meets the ground, or 8 m ahead if it doesn't.
    if (fwd.y < -0.05f) {
        const float t = -m_camPos.y / fwd.y;
        if (t > 0.0f && t < 60.0f) return m_camPos + fwd * t + glm::vec3(0, 0.5f, 0);
    }
    glm::vec3 p8 = m_camPos + fwd * 8.0f;
    p8.y = std::max(p8.y, 0.5f);
    return p8;
}

void Editor::FocusSelection() {
    if (!m_selected.Valid()) return;
    const glm::vec3 target = glm::vec3(m_world.ComputeWorldMatrix(m_selected)[3]);
    float radius = 1.5f;
    if (auto* mr = m_selected.TryGet<MeshRendererComponent>(); mr && mr->mesh)
        radius = std::max(radius, mr->mesh->BoundsRadius() * glm::length(m_selected.Local().scale));
    const float y = glm::radians(m_camYaw), p = glm::radians(m_camPitch);
    const glm::vec3 fwd{std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)};
    m_camPos = target - fwd * (radius * 3.0f + 2.0f);
}

Entity Editor::PickAt(glm::vec2 pixel) {
    // Ray through the pixel, from the editor camera.
    const glm::vec2 ndc{pixel.x / m_viewportSize.x * 2.0f - 1.0f, 1.0f - pixel.y / m_viewportSize.y * 2.0f};
    const glm::mat4 inv = glm::inverse(EditorProjection() * EditorView());
    glm::vec4 a = inv * glm::vec4(ndc, -1.0f, 1.0f), b = inv * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec3 origin = glm::vec3(a) / a.w;
    const glm::vec3 dir = glm::normalize(glm::vec3(b) / b.w - origin);

    Entity best;
    float bestT = std::numeric_limits<float>::max();
    for (auto [e, t, mr] : m_world.Registry().view<TransformComponent, MeshRendererComponent>().each()) {
        if (!mr.mesh || !mr.visible) continue;
        // Into the mesh's local space, then a slab test against its bounding box.
        const glm::mat4 invWorld = glm::inverse(t.world);
        const glm::vec3 o = glm::vec3(invWorld * glm::vec4(origin, 1.0f));
        const glm::vec3 d = glm::vec3(invWorld * glm::vec4(dir, 0.0f));
        const glm::vec3 lo = mr.mesh->BoundsMin(), hi = mr.mesh->BoundsMax();
        float tmin = 0.0f, tmax = std::numeric_limits<float>::max();
        bool hit = true;
        for (int i = 0; i < 3 && hit; ++i) {
            if (std::abs(d[i]) < 1e-8f) {
                if (o[i] < lo[i] || o[i] > hi[i]) hit = false;
                continue;
            }
            float t1 = (lo[i] - o[i]) / d[i], t2 = (hi[i] - o[i]) / d[i];
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) hit = false;
        }
        if (!hit) continue;
        const glm::vec3 worldHit = glm::vec3(t.world * glm::vec4(o + d * tmin, 1.0f));
        const float dist = glm::length(worldHit - origin);
        if (dist < bestT) {
            bestT = dist;
            best = Entity(e, &m_world);
        }
    }
    // Clicking a part of a model selects the whole model (hold Ctrl for the part).
    if (best && !ImGui::GetIO().KeyCtrl)
        for (Entity p = best; p.Valid(); p = p.Parent())
            if (p.Has<ModelInstanceComponent>()) return p;
    return best;
}

void Editor::DrawSelectionBox(const glm::mat4& viewProj) {
    if (!m_selected.Valid()) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto drawBox = [&](const glm::mat4& world, glm::vec3 lo, glm::vec3 hi) {
        ImVec2 pts[8];
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 c{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
            const glm::vec4 clip = viewProj * world * glm::vec4(c, 1.0f);
            if (clip.w <= 0.01f) return; // behind the camera
            const glm::vec2 ndc = glm::vec2(clip) / clip.w;
            pts[i] = ImVec2(m_viewportPos.x + (ndc.x * 0.5f + 0.5f) * m_viewportSize.x,
                            m_viewportPos.y + (0.5f - ndc.y * 0.5f) * m_viewportSize.y);
        }
        static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (auto& ed : edges) dl->AddLine(pts[ed[0]], pts[ed[1]], IM_COL32(255, 140, 40, 200), 1.5f);
    };
    auto visit = [&](auto& self, Entity e) -> void {
        if (auto* mr = e.TryGet<MeshRendererComponent>(); mr && mr->mesh)
            drawBox(e.Get<TransformComponent>().world, mr->mesh->BoundsMin(), mr->mesh->BoundsMax());
        for (Entity c : e.Children()) self(self, c);
    };
    visit(visit, m_selected);
}

void Editor::DrawViewport() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    m_viewportFocused = ImGui::IsWindowFocused();
    m_viewportHovered = ImGui::IsWindowHovered();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const glm::vec2 size{std::max(avail.x, 16.0f), std::max(avail.y, 16.0f)};
    if (size != m_viewportSize) {
        m_viewportSize = size;
        Renderer::Resize(int(size.x), int(size.y));
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    m_viewportPos = {pos.x, pos.y};

    // The renderer drew last frame's image into a texture; OpenGL textures are bottom-up, so flip V.
    ImGui::Image(ImTextureID(std::uintptr_t(Renderer::OutputTexture())), avail, ImVec2(0, 1), ImVec2(1, 0));

    // Drop a model (or a scene) from the Assets panel onto the viewport
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            const std::string path(static_cast<const char*>(p->Data));
            const std::string ext = Extension(path);
            if (ext == "glb" || ext == "gltf") m_selected = InstantiateModel(path, SpawnPoint());
            else if (ext == "json") OpenScene(path);
        }
        ImGui::EndDragDropTarget();
    }

    if (!m_playing) {
        const glm::mat4 view = EditorView(), proj = EditorProjection();
        DrawSelectionBox(proj * view);

        // Gizmo
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(pos.x, pos.y, size.x, size.y);
        bool usingGizmo = false;
        if (m_selected.Valid()) {
            glm::mat4 world = m_world.ComputeWorldMatrix(m_selected);
            const ImGuizmo::OPERATION ops[3] = {ImGuizmo::TRANSLATE, ImGuizmo::ROTATE, ImGuizmo::SCALE};
            const bool snapping = m_snap || ImGui::GetIO().KeyCtrl;
            const float snapValues[3] = {0.5f, 15.0f, 0.1f};
            const float snap[3] = {snapValues[m_gizmoOperation], snapValues[m_gizmoOperation], snapValues[m_gizmoOperation]};
            // Snapshot for undo *before* the drag changes anything (hover state is from last frame).
            if (m_viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGuizmo::IsOver()) PushUndo();
            if (ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj), ops[m_gizmoOperation],
                                     m_gizmoLocal || m_gizmoOperation == 2 ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
                                     glm::value_ptr(world), nullptr, snapping ? snap : nullptr)) {
                // Back to the entity's local space (relative to its parent).
                glm::mat4 local = world;
                if (Entity parent = m_selected.Parent()) local = glm::inverse(m_world.ComputeWorldMatrix(parent)) * world;
                Transform& t = m_selected.Local();
                glm::vec3 skew;
                glm::vec4 persp;
                glm::decompose(local, t.scale, t.rotation, t.position, skew, persp);
                t.rotation = glm::normalize(t.rotation);
            }
            usingGizmo = ImGuizmo::IsUsing();
        }
        m_gizmoWasUsing = usingGizmo;

        // Click to select
        if (m_viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver() && !usingGizmo) {
            const ImVec2 mouse = ImGui::GetMousePos();
            m_selected = PickAt({mouse.x - pos.x, mouse.y - pos.y});
        }

        // Toolbar overlay
        ImGui::SetCursorScreenPos(ImVec2(pos.x + 8, pos.y + 8));
        const char* labels[3] = {"Move (W)", "Rotate (E)", "Scale (R)"};
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine();
            const bool active = m_gizmoOperation == i;
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
            if (ImGui::SmallButton(labels[i])) m_gizmoOperation = i;
            if (active) ImGui::PopStyleColor();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(m_gizmoLocal ? "Local" : "World")) m_gizmoLocal = !m_gizmoLocal;
        ImGui::SameLine();
        ImGui::Checkbox("Snap", &m_snap);
        ImGui::SameLine();
        ImGui::Checkbox("Preview FX", &previewEffects);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run animations and particles while editing");
    } else {
        ImGui::SetCursorScreenPos(ImVec2(pos.x + 8, pos.y + 8));
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "PLAYING - click the view to control the game, Stop to return");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// ==========================================================================================
// Hierarchy
// ==========================================================================================
void Editor::DrawHierarchy() {
    ImGui::Begin("Hierarchy", &m_showHierarchy);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Search...", m_hierarchyFilter, sizeof(m_hierarchyFilter));

    ImGui::BeginChild("tree");
    const std::string filter = m_hierarchyFilter;
    if (!filter.empty()) {
        // Flat, filtered list
        std::vector<Entity> all;
        CollectOrdered(m_world, all);
        for (Entity e : all) {
            const std::string& name = e.Name();
            auto lower = [](std::string s) {
                std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                return s;
            };
            if (lower(name).find(lower(filter)) == std::string::npos) continue;
            ImGui::PushID(int(entt::to_integral(e.Handle())));
            if (ImGui::Selectable(name.c_str(), m_selected == e)) m_selected = e;
            ImGui::PopID();
        }
    } else {
        for (Entity root : SortedRoots(m_world)) DrawHierarchyNode(root);
    }

    // Empty space: drop to un-parent, right-click to create
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, std::max(ImGui::GetContentRegionAvail().y, 40.0f)));
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            const auto handle = *static_cast<const entt::entity*>(p->Data);
            Reparent(Entity(handle, &m_world), {});
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            const std::string path(static_cast<const char*>(p->Data));
            if (Extension(path) == "glb" || Extension(path) == "gltf") m_selected = InstantiateModel(path, SpawnPoint());
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked()) m_selected = {};
    if (!m_playing && ImGui::BeginPopupContextItem("hierarchy_bg")) {
        for (const char* kind : {"Empty", "Cube", "Sphere", "Plane", "Capsule", "Crate", "Ball", "Point Light", "Sun", "Camera", "Player", "Brazier"})
            if (ImGui::MenuItem(std::format("Create {}", kind).c_str())) m_selected = Create(kind);
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::End();
}

void Editor::DrawHierarchyNode(Entity e) {
    const auto children = e.Children();
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnDoubleClick;
    if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (m_selected == e) flags |= ImGuiTreeNodeFlags_Selected;
    // Keep the selection visible: open its ancestors.
    if (m_selected.Valid() && IsAncestor(e, m_selected)) ImGui::SetNextItemOpen(true, ImGuiCond_Always);

    std::string label = e.Name();
    if (e.Has<AnimatorComponent>()) label += "  [animated]";
    else if (e.Has<ModelInstanceComponent>()) label += "  [model]";
    else if (e.Has<ParticleEmitterComponent>()) label += "  [fx]";
    else if (e.Has<LightComponent>()) label += "  [light]";
    else if (e.Has<CameraComponent>()) label += "  [camera]";
    else if (e.Has<ScriptComponent>()) label += "  [script]";

    const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(std::uintptr_t(entt::to_integral(e.Handle()))), flags, "%s", label.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) m_selected = e;

    if (!m_playing && ImGui::BeginDragDropSource()) {
        const entt::entity handle = e.Handle();
        ImGui::SetDragDropPayload(kEntityPayload, &handle, sizeof(handle));
        ImGui::Text("Move %s", e.Name().c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            Entity child(*static_cast<const entt::entity*>(p->Data), &m_world);
            Reparent(child, e);
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            const std::string path(static_cast<const char*>(p->Data));
            if (Extension(path) == "lua") {
                PushUndo();
                e.AddScript<LuaScript>(path);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (!m_playing && ImGui::BeginPopupContextItem()) {
        m_selected = e;
        if (ImGui::MenuItem("Duplicate", "Ctrl+D")) DuplicateSelected();
        if (ImGui::MenuItem("Delete", "Del")) DeleteSelected();
        if (ImGui::MenuItem("Focus", "F")) FocusSelection();
        if (ImGui::BeginMenu("Create child")) {
            for (const char* kind : {"Empty", "Cube", "Sphere", "Point Light"})
                if (ImGui::MenuItem(kind)) {
                    Entity c = Create(kind);
                    Reparent(c, e);
                    c.Local().position = glm::vec3(0.0f);
                    m_selected = c;
                }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    if (open) {
        if (e.Valid())
            for (Entity c : children)
                if (c.Valid()) DrawHierarchyNode(c);
        ImGui::TreePop();
    }
}

// ==========================================================================================
// Inspector
// ==========================================================================================
void Editor::DrawInspector() {
    ImGui::Begin("Inspector", &m_showInspector);
    Entity e = m_selected;
    if (!e.Valid()) {
        ImGui::TextDisabled("Select something in the Viewport or the Hierarchy.");
        ImGui::End();
        return;
    }
    ImGui::PushID(int(entt::to_integral(e.Handle())));

    // Name
    std::string name = e.Name();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##name", &name)) e.Get<NameComponent>().name = name;
    if (Activated()) PushUndo();

    // Transform (rotation edited as Euler degrees; cached so the numbers don't jump around)
    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        Transform& t = e.Local();
        ImGui::DragFloat3("Position", glm::value_ptr(t.position), 0.05f);
        if (Activated()) PushUndo();
        if (m_eulerEntity != e.Handle() || t.rotation != m_eulerSource) {
            m_euler = glm::degrees(glm::eulerAngles(t.rotation));
            m_eulerEntity = e.Handle();
        }
        if (ImGui::DragFloat3("Rotation", glm::value_ptr(m_euler), 0.5f)) t.rotation = glm::quat(glm::radians(m_euler));
        if (Activated()) PushUndo();
        m_eulerSource = t.rotation;
        ImGui::DragFloat3("Scale", glm::value_ptr(t.scale), 0.02f);
        if (Activated()) PushUndo();
    }

    auto removeButton = [&](const char* id) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 14.0f);
        ImGui::PushID(id);
        const bool clicked = !m_playing && ImGui::SmallButton("x");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove component");
        ImGui::PopID();
        if (clicked) PushUndo();
        return clicked;
    };

    // Model instance
    if (auto* mi = e.TryGet<ModelInstanceComponent>()) {
        if (ImGui::CollapsingHeader("Model", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextWrapped("%s", mi->path.c_str());
            bool colliders = mi->meshColliders;
            if (ImGui::Checkbox("Solid (mesh colliders)", &colliders) && colliders && !mi->meshColliders) {
                PushUndo();
                m_world.GetPhysics().AddMeshColliders(e);
            }
        }
    }

    // Mesh renderer + material
    if (auto* mr = e.TryGet<MeshRendererComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Mesh Renderer", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_mesh")) keep = false;
            const std::string source = mr->mesh ? mr->mesh->Source() : std::string();
            const char* shapes[] = {"builtin:cube:1", "builtin:sphere:0.5:32:16", "builtin:plane:10:10", "builtin:capsule:0.35:0.55:24:8"};
            if (ImGui::BeginCombo("Mesh", source.empty() ? "(from model)" : source.c_str())) {
                for (const char* s : shapes)
                    if (ImGui::Selectable(s, source == s)) {
                        PushUndo();
                        mr->mesh = Assets::LoadMesh(s);
                    }
                ImGui::EndCombo();
            }
            ImGui::Checkbox("Visible", &mr->visible);

            if (mr->material) {
                Material& m = *mr->material;
                long users = 0;
                for (auto [oe, omr] : m_world.Registry().view<MeshRendererComponent>().each())
                    if (omr.material == mr->material) ++users;
                ImGui::SeparatorText(std::format("Material: {}{}", m.Name(), users > 1 ? std::format(" (shared by {})", users) : "").c_str());
                if (users > 1 && !m_playing && ImGui::SmallButton("Make unique")) {
                    PushUndo();
                    mr->material = std::make_shared<Material>(m);
                    ImGui::PopID();
                    ImGui::End();
                    return;
                }
                auto getF = [&](const char* n, float def) {
                    const auto* v = m.GetParam(n);
                    return v && std::holds_alternative<float>(*v) ? std::get<float>(*v) : def;
                };
                auto getV = [&](const char* n, glm::vec4 def) {
                    const auto* v = m.GetParam(n);
                    return v && std::holds_alternative<glm::vec4>(*v) ? std::get<glm::vec4>(*v) : def;
                };
                auto getV3 = [&](const char* n, glm::vec3 def) {
                    const auto* v = m.GetParam(n);
                    return v && std::holds_alternative<glm::vec3>(*v) ? std::get<glm::vec3>(*v) : def;
                };
                glm::vec4 base = getV("u_BaseColor", glm::vec4(1.0f));
                if (ImGui::ColorEdit4("Base colour", glm::value_ptr(base))) m.Set("u_BaseColor", base);
                if (Activated()) PushUndo();
                float metallic = getF("u_Metallic", 0.0f), roughness = getF("u_Roughness", 0.6f);
                if (ImGui::SliderFloat("Metallic", &metallic, 0.0f, 1.0f)) m.Set("u_Metallic", metallic);
                if (Activated()) PushUndo();
                if (ImGui::SliderFloat("Roughness", &roughness, 0.0f, 1.0f)) m.Set("u_Roughness", roughness);
                if (Activated()) PushUndo();
                glm::vec3 emissive = getV3("u_Emissive", glm::vec3(0.0f));
                if (ImGui::ColorEdit3("Emissive", glm::value_ptr(emissive), ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float))
                    m.Set("u_Emissive", emissive);
                if (Activated()) PushUndo();
                const auto* uvp = m.GetParam("u_UVScale");
                glm::vec2 uv = uvp && std::holds_alternative<glm::vec2>(*uvp) ? std::get<glm::vec2>(*uvp) : glm::vec2(1.0f);
                if (ImGui::DragFloat2("UV scale", glm::value_ptr(uv), 0.05f)) m.Set("u_UVScale", uv);
                if (Activated()) PushUndo();
                if (ImGui::Checkbox("Double-sided", &m.state.doubleSided)) {}

                // Texture slots: drop images from the Assets panel onto them
                for (const auto& slot : m.Textures()) {
                    const Texture* tex = Assets::Get(slot.texture);
                    ImGui::PushID(slot.sampler.c_str());
                    ImGui::Image(ImTextureID(std::uintptr_t(tex ? tex->Id() : 0)), ImVec2(28, 28));
                    if (ImGui::BeginDragDropTarget()) {
                        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                            const std::string path(static_cast<const char*>(p->Data));
                            const std::string ext = Extension(path);
                            if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "tga" || ext == "bmp") {
                                PushUndo();
                                const bool srgb = slot.sampler == "u_AlbedoMap" || slot.sampler == "u_EmissiveMap";
                                m.SetTexture(slot.sampler, Assets::LoadTextureSource(path, srgb));
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }
                    ImGui::SameLine();
                    ImGui::BeginGroup();
                    ImGui::TextUnformatted(slot.sampler.c_str() + 2); // drop "u_"
                    ImGui::TextDisabled("%s", tex ? FileName(tex->Name()).c_str() : "-");
                    ImGui::EndGroup();
                    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 20.0f);
                    if (ImGui::SmallButton("x")) {
                        PushUndo();
                        m.SetTexture(slot.sampler, slot.sampler == "u_NormalMap" ? Assets::FlatNormalTexture() : Assets::WhiteTexture());
                    }
                    ImGui::PopID();
                }
            }
        }
        if (!keep) e.Remove<MeshRendererComponent>();
    }

    // Light
    if (auto* l = e.TryGet<LightComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Light", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_light")) keep = false;
            int type = l->type == LightComponent::Type::Directional ? 0 : 1;
            if (ImGui::Combo("Type", &type, "Directional (sun)\0Point\0")) {
                PushUndo();
                l->type = type == 0 ? LightComponent::Type::Directional : LightComponent::Type::Point;
            }
            ImGui::ColorEdit3("Colour", glm::value_ptr(l->color));
            if (Activated()) PushUndo();
            ImGui::DragFloat("Intensity", &l->intensity, 0.05f, 0.0f, 1000.0f);
            if (Activated()) PushUndo();
            if (l->type == LightComponent::Type::Point) {
                ImGui::DragFloat("Range", &l->range, 0.1f, 0.1f, 500.0f);
                if (Activated()) PushUndo();
                ImGui::SliderFloat("Flicker", &l->flicker, 0.0f, 1.0f);
                if (Activated()) PushUndo();
            } else {
                ImGui::TextDisabled("Rotate the entity to aim the sun.");
            }
        }
        if (!keep) e.Remove<LightComponent>();
    }

    // Animator
    if (auto* a = e.TryGet<AnimatorComponent>()) {
        if (ImGui::CollapsingHeader("Animator", ImGuiTreeNodeFlags_DefaultOpen)) {
            const std::string current = a->CurrentClip().empty() ? a->clip : a->CurrentClip();
            if (ImGui::BeginCombo("Clip", current.c_str())) {
                for (const auto& c : a->clips)
                    if (ImGui::Selectable(std::format("{}  ({:.2f} s)", c->name, c->duration).c_str(), c->name == current)) {
                        PushUndo();
                        a->Play(c->name, 0.25f);
                        a->clip = c->name;
                    }
                ImGui::EndCombo();
            }
            ImGui::SliderFloat("Speed", &a->speed, 0.0f, 3.0f);
            if (Activated()) PushUndo();
            ImGui::Checkbox("Playing", &a->playing);
            ImGui::SameLine();
            ImGui::Checkbox("Loop", &a->loop);
            ImGui::SameLine();
            ImGui::Checkbox("In place", &a->inPlace);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cancel the root bone's travel; the game moves the entity instead.");
            if (!a->InBlendSpace() && a->m_current >= 0 && std::size_t(a->m_current) < a->clips.size()) {
                float t = a->Time();
                if (ImGui::SliderFloat("Time", &t, 0.0f, a->clips[std::size_t(a->m_current)]->duration, "%.2f s")) a->SetTime(t);
            }

            ImGui::SeparatorText("Blend space (parameter -> clip)");
            int eraseAt = -1;
            for (std::size_t i = 0; i < a->blendSpace.size(); ++i) {
                auto& p = a->blendSpace[i];
                ImGui::PushID(int(i));
                ImGui::SetNextItemWidth(70);
                ImGui::DragFloat("##v", &p.value, 0.05f);
                if (Activated()) PushUndo();
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 30);
                if (ImGui::BeginCombo("##c", p.clip.c_str())) {
                    for (const auto& c : a->clips)
                        if (ImGui::Selectable(c->name.c_str(), c->name == p.clip)) {
                            PushUndo();
                            p.clip = c->name;
                        }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("-")) eraseAt = int(i);
                ImGui::PopID();
            }
            if (eraseAt >= 0) {
                PushUndo();
                a->blendSpace.erase(a->blendSpace.begin() + eraseAt);
            }
            if (ImGui::SmallButton("+ point") && !a->clips.empty()) {
                PushUndo();
                const float next = a->blendSpace.empty() ? 0.0f : a->blendSpace.back().value + 1.0f;
                a->blendSpace.push_back({a->clips[std::min(a->blendSpace.size(), a->clips.size() - 1)]->name, next});
            }
            std::stable_sort(a->blendSpace.begin(), a->blendSpace.end(),
                             [](const auto& x, const auto& y) { return x.value < y.value; });
            if (!a->blendSpace.empty()) {
                ImGui::SameLine();
                if (a->InBlendSpace()) ImGui::TextDisabled("(active)");
                else if (ImGui::SmallButton("Use blend space")) {
                    PushUndo();
                    a->UseBlendSpace();
                }
                const float lo = a->blendSpace.front().value, hi = a->blendSpace.back().value;
                if (ImGui::SliderFloat("Parameter", &a->blendParameter, lo, hi > lo ? hi : lo + 1.0f)) a->UseBlendSpace();
                ImGui::TextDisabled("A Player's CharacterMovement sets the parameter to its speed.");
            }
            if (!a->weights.empty()) {
                std::string w;
                for (const auto& [name, weight] : a->weights) w += std::format("{} {:.0f}%  ", name, weight * 100.0f);
                ImGui::TextDisabled("Now: %s", w.c_str());
            }
            if (!previewEffects && !m_playing) ImGui::TextDisabled("Turn on 'Preview FX' in the viewport to see it move.");
        }
    }

    // Particle emitter
    if (auto* pe = e.TryGet<ParticleEmitterComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Particle Emitter", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_fx")) keep = false;
            if (ImGui::BeginCombo("Preset", pe->preset.c_str())) {
                for (const std::string& p : ParticlePresetNames())
                    if (ImGui::Selectable(p.c_str(), p == pe->preset)) {
                        PushUndo();
                        *pe = ParticlePreset(p);
                    }
                ImGui::EndCombo();
            }
            auto undoable = [&](bool changed) {
                if (Activated()) PushUndo();
                if (changed) pe->preset = pe->preset.empty() || pe->preset.back() == '*' ? pe->preset : pe->preset + "*";
            };
            undoable(ImGui::Checkbox("Emitting", &pe->emitting));
            ImGui::SameLine();
            if (ImGui::SmallButton("Burst 30")) pe->Burst(30);
            ImGui::SameLine();
            ImGui::TextDisabled("%zu alive", pe->particles.size());
            undoable(ImGui::DragFloat("Rate /s", &pe->rate, 0.5f, 0.0f, 5000.0f));
            undoable(ImGui::DragInt("Burst on start", &pe->burstOnStart, 1.0f, 0, 5000));
            undoable(ImGui::DragInt("Max particles", &pe->maxParticles, 5.0f, 1, 20000));
            undoable(ImGui::DragFloatRange2("Lifetime", &pe->lifetimeMin, &pe->lifetimeMax, 0.02f, 0.01f, 60.0f, "%.2f s"));
            if (ImGui::TreeNodeEx("Spawn + motion", ImGuiTreeNodeFlags_DefaultOpen)) {
                undoable(ImGui::DragFloat("Spawn radius", &pe->spawnRadius, 0.01f, 0.0f, 100.0f));
                undoable(ImGui::DragFloat3("Spawn box", glm::value_ptr(pe->spawnBox), 0.01f, 0.0f, 100.0f));
                undoable(ImGui::DragFloat3("Velocity", glm::value_ptr(pe->velocity), 0.02f));
                undoable(ImGui::SliderFloat("Spread", &pe->spread, 0.0f, 1.0f));
                undoable(ImGui::SliderFloat("Speed variation", &pe->speedVariation, 0.0f, 1.0f));
                undoable(ImGui::DragFloat3("Gravity", glm::value_ptr(pe->gravity), 0.05f));
                undoable(ImGui::DragFloat("Drag", &pe->drag, 0.02f, 0.0f, 20.0f));
                undoable(ImGui::DragFloat("Spin", &pe->spin, 0.05f, 0.0f, 50.0f));
                ImGui::TreePop();
            }
            if (ImGui::TreeNodeEx("Look", ImGuiTreeNodeFlags_DefaultOpen)) {
                undoable(ImGui::DragFloatRange2("Size start/end", &pe->sizeStart, &pe->sizeEnd, 0.005f, 0.0f, 50.0f, "%.3f m"));
                undoable(ImGui::SliderFloat("Size variation", &pe->sizeVariation, 0.0f, 1.0f));
                undoable(ImGui::ColorEdit4("Colour start", glm::value_ptr(pe->colorStart)));
                undoable(ImGui::ColorEdit4("Colour end", glm::value_ptr(pe->colorEnd)));
                undoable(ImGui::DragFloat("Brightness", &pe->intensity, 0.05f, 0.0f, 100.0f));
                int blend = int(pe->blend), shape = int(pe->shape);
                if (ImGui::Combo("Blend", &blend, "Additive (glow)\0Alpha (smoke)\0")) {
                    PushUndo();
                    pe->blend = ParticleEmitterComponent::Blend(blend);
                }
                if (ImGui::Combo("Shape", &shape, "Soft\0Smoke\0Spark\0")) {
                    PushUndo();
                    pe->shape = ParticleEmitterComponent::Shape(shape);
                }
                undoable(ImGui::DragFloat("Stretch", &pe->stretch, 0.002f, 0.0f, 1.0f));
                ImGui::TreePop();
            }
            ImGui::TextDisabled("Rotate the entity to aim the velocity.");
        }
        if (!keep) e.Remove<ParticleEmitterComponent>();
    }

    // Camera
    if (auto* c = e.TryGet<CameraComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_cam")) keep = false;
            ImGui::DragFloat("Field of view", &c->fovDegrees, 0.2f, 10.0f, 150.0f);
            ImGui::DragFloat("Near", &c->nearPlane, 0.01f, 0.001f, 10.0f);
            ImGui::DragFloat("Far", &c->farPlane, 1.0f, 1.0f, 10000.0f);
            ImGui::Checkbox("Primary (renders the game)", &c->primary);
        }
        if (!keep) e.Remove<CameraComponent>();
    }

    // Rigid body
    if (auto* rb = e.TryGet<RigidBodyComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Rigid Body", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_rb")) keep = false;
            int type = int(rb->type);
            if (ImGui::Combo("Body", &type, "Static\0Dynamic\0Kinematic\0")) {
                PushUndo();
                rb->type = BodyType(type);
            }
            int shape = int(rb->collider.shape);
            if (ImGui::Combo("Shape", &shape, "Box\0Sphere\0Capsule\0Mesh (static)\0")) {
                PushUndo();
                rb->collider.shape = Collider::Shape(shape);
            }
            switch (rb->collider.shape) {
                case Collider::Shape::Box: ImGui::DragFloat3("Half size", glm::value_ptr(rb->collider.halfExtents), 0.01f, 0.01f, 1000.0f); break;
                case Collider::Shape::Sphere: ImGui::DragFloat("Radius", &rb->collider.radius, 0.01f, 0.01f, 1000.0f); break;
                case Collider::Shape::Capsule:
                    ImGui::DragFloat("Radius", &rb->collider.radius, 0.01f, 0.01f, 1000.0f);
                    ImGui::DragFloat("Half height", &rb->collider.halfHeight, 0.01f, 0.01f, 1000.0f);
                    break;
                case Collider::Shape::Mesh: ImGui::TextDisabled("Uses this entity's mesh."); break;
            }
            if (rb->type == BodyType::Dynamic) ImGui::DragFloat("Mass (kg, 0 = auto)", &rb->mass, 0.1f, 0.0f, 100000.0f);
            ImGui::SliderFloat("Friction", &rb->friction, 0.0f, 1.0f);
            ImGui::SliderFloat("Bounciness", &rb->restitution, 0.0f, 1.0f);
            ImGui::TextDisabled("Changes apply when you press Play.");
        }
        if (!keep) e.Remove<RigidBodyComponent>();
    }

    // Character
    if (auto* cc = e.TryGet<CharacterControllerComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Character Controller", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_cc")) keep = false;
            ImGui::DragFloat("Height", &cc->height, 0.01f, 0.2f, 10.0f);
            ImGui::DragFloat("Radius", &cc->radius, 0.01f, 0.05f, 5.0f);
            ImGui::DragFloat("Max slope", &cc->maxSlopeDegrees, 0.5f, 0.0f, 89.0f);
            ImGui::DragFloat("Step height", &cc->stepHeight, 0.01f, 0.0f, 2.0f);
            ImGui::DragFloat("Jump speed", &cc->jumpSpeed, 0.05f, 0.0f, 50.0f);
            ImGui::DragFloat("Push strength", &cc->pushStrength, 10.0f, 0.0f, 100000.0f);
        }
        if (!keep) e.Remove<CharacterControllerComponent>();
    }

    // Audio
    if (auto* a = e.TryGet<AudioSourceComponent>()) {
        bool keep = true;
        if (ImGui::CollapsingHeader("Audio Source", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_audio")) keep = false;
            ImGui::InputText("Clip", &a->clip);
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                    PushUndo();
                    a->clip = static_cast<const char*>(p->Data);
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Preview")) Audio::Play(a->clip, a->volume);
            ImGui::SliderFloat("Volume", &a->volume, 0.0f, 2.0f);
            ImGui::Checkbox("Loop", &a->loop);
            ImGui::SameLine();
            ImGui::Checkbox("3D", &a->spatial);
            ImGui::SameLine();
            ImGui::Checkbox("Play on start", &a->playOnStart);
            if (a->spatial) ImGui::DragFloatRange2("Distance", &a->minDistance, &a->maxDistance, 0.1f, 0.1f, 1000.0f);
        }
        if (!keep) e.Remove<AudioSourceComponent>();
    }

    // Scripts
    if (auto* sc = e.TryGet<ScriptComponent>()) {
        int removeIndex = -1;
        for (std::size_t i = 0; i < sc->scripts.size(); ++i) {
            ScriptableEntity* s = sc->scripts[i].get();
            const char* type = s->TypeName() ? s->TypeName() : "C++ script";
            ImGui::PushID(int(i));
            if (ImGui::CollapsingHeader(type, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
                if (removeButton("rm_script")) removeIndex = int(i);
                if (auto* lua = dynamic_cast<LuaScript*>(s)) {
                    ImGui::TextWrapped("%s%s", lua->Path().c_str(), lua->HasError() ? "   (ERROR - see Console)" : "");
                    ImGui::SeparatorText("Properties (self.<name>)");
                    std::string eraseKey;
                    for (auto& [key, value] : lua->properties) {
                        ImGui::PushID(key.c_str());
                        if (auto* d = std::get_if<double>(&value)) {
                            float f = float(*d);
                            if (ImGui::DragFloat(key.c_str(), &f, 0.05f)) *d = f;
                        } else if (auto* b = std::get_if<bool>(&value)) {
                            ImGui::Checkbox(key.c_str(), b);
                        } else if (auto* str = std::get_if<std::string>(&value)) {
                            ImGui::InputText(key.c_str(), str);
                        }
                        if (Activated()) PushUndo();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("-")) eraseKey = key;
                        ImGui::PopID();
                    }
                    if (!eraseKey.empty()) {
                        PushUndo();
                        lua->properties.erase(eraseKey);
                    }
                    static std::string newKey;
                    ImGui::SetNextItemWidth(120);
                    ImGui::InputTextWithHint("##newprop", "new property", &newKey);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+ number") && !newKey.empty()) {
                        PushUndo();
                        lua->properties[newKey] = 0.0;
                        newKey.clear();
                    }
                    ImGui::TextDisabled("Property changes apply on Play (scripts start fresh).");
                } else {
                    json data = json::object();
                    s->Save(data);
                    if (!data.empty()) {
                        for (auto& [k, v] : data.items())
                            if (EditJson(k.c_str(), v)) s->Load(data);
                    } else {
                        ImGui::TextDisabled("No editable settings.");
                    }
                }
            }
            ImGui::PopID();
        }
        if (removeIndex >= 0) {
            sc->scripts.erase(sc->scripts.begin() + removeIndex);
            sc->created.erase(sc->created.begin() + removeIndex);
            if (sc->scripts.empty()) e.Remove<ScriptComponent>();
        }
    }

    // Game components registered with SceneSerializer (e.g. Spin, Wave in the Sandbox)
    for (const std::string& comp : SceneSerializer::ComponentNames()) {
        json data;
        if (!SceneSerializer::ComponentToJson(comp, e, data)) continue;
        bool keep = true;
        ImGui::PushID(comp.c_str());
        if (ImGui::CollapsingHeader(comp.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap)) {
            if (removeButton("rm_custom")) keep = false;
            bool changed = false;
            if (data.is_object())
                for (auto& [k, v] : data.items()) changed |= EditJson(k.c_str(), v);
            else
                changed = EditJson("value", data);
            if (changed) SceneSerializer::ComponentFromJson(comp, e, data);
        }
        ImGui::PopID();
        if (!keep) SceneSerializer::RemoveComponent(comp, e);
    }

    // Add component
    ImGui::Spacing();
    ImGui::Separator();
    if (!m_playing && ImGui::Button("Add component", ImVec2(-1, 0))) ImGui::OpenPopup("add_component");
    if (ImGui::BeginPopup("add_component")) {
        auto item = [&](const char* label, bool already) { return ImGui::MenuItem(label, nullptr, false, !already); };
        if (item("Mesh Renderer (cube)", e.Has<MeshRendererComponent>())) {
            PushUndo();
            e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:cube:1"), Material::CreateLit("New Material"));
        }
        if (item("Point Light", e.Has<LightComponent>())) {
            PushUndo();
            e.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1, 0.9f, 0.7f}, 15.0f, 8.0f});
        }
        if (item("Camera", e.Has<CameraComponent>())) {
            PushUndo();
            e.Add<CameraComponent>();
        }
        if (item("Rigid Body (dynamic box)", e.Has<RigidBodyComponent>())) {
            PushUndo();
            e.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box(glm::vec3(0.5f))));
        }
        if (item("Rigid Body (static box)", e.Has<RigidBodyComponent>())) {
            PushUndo();
            e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        }
        if (item("Character Controller", e.Has<CharacterControllerComponent>())) {
            PushUndo();
            e.Add<CharacterControllerComponent>();
        }
        if (item("Audio Source", e.Has<AudioSourceComponent>())) {
            PushUndo();
            e.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 1.0f, true);
        }
        if (ImGui::BeginMenu("Particle Emitter", !e.Has<ParticleEmitterComponent>())) {
            for (const std::string& p : ParticlePresetNames())
                if (ImGui::MenuItem(p.c_str())) {
                    PushUndo();
                    e.Add<ParticleEmitterComponent>(ParticlePreset(p));
                }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::BeginMenu("Script")) {
            for (const auto& f : fs::List("assets/scripts/"))
                if (Extension(f) == "lua" && ImGui::MenuItem(FileName(f).c_str())) {
                    PushUndo();
                    e.AddScript<LuaScript>(f);
                }
            ImGui::Separator();
            if (ImGui::MenuItem("Character Movement (C++)")) {
                PushUndo();
                e.AddScript<CharacterMovement>();
            }
            if (ImGui::MenuItem("Fly Camera (C++)")) {
                PushUndo();
                e.AddScript<FlyCamera>(e.Local().position, -90.0f, 0.0f);
            }
            ImGui::EndMenu();
        }
        for (const std::string& comp : SceneSerializer::ComponentNames())
            if (item(comp.c_str(), SceneSerializer::HasComponent(comp, e))) {
                PushUndo();
                SceneSerializer::AddComponent(comp, e);
            }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::End();
}

void Editor::DrawEnvironment() {
    ImGui::Begin("Environment", &m_showEnvironment);
    Environment& env = m_world.environment;
    ImGui::ColorEdit3("Sky (top)", glm::value_ptr(env.skyZenith));
    if (Activated()) PushUndo();
    ImGui::ColorEdit3("Sky (horizon)", glm::value_ptr(env.skyHorizon));
    if (Activated()) PushUndo();
    ImGui::ColorEdit3("Ground", glm::value_ptr(env.groundColor));
    if (Activated()) PushUndo();
    ImGui::SliderFloat("Ambient", &env.ambientIntensity, 0.0f, 3.0f);
    if (Activated()) PushUndo();
    ImGui::SliderFloat("Fog", &env.fogDensity, 0.0f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic);
    if (Activated()) PushUndo();
    ImGui::SliderFloat("Exposure", &env.exposure, 0.05f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    if (Activated()) PushUndo();
    ImGui::Checkbox("Shadows", &env.shadows);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##shadowdist", &env.shadowDistance, 5.0f, 300.0f, "range %.0f m");
    ImGui::End();
}

// ==========================================================================================
// Assets + console
// ==========================================================================================
void Editor::DrawAssets() {
    ImGui::Begin("Assets", &m_showAssets);
    const char* tabs[] = {"Models", "Textures", "Scripts", "Audio", "Scenes"};
    if (ImGui::BeginTabBar("asset_tabs")) {
        for (int i = 0; i < 5; ++i)
            if (ImGui::BeginTabItem(tabs[i])) {
                m_assetTab = i;
                ImGui::EndTabItem();
            }
        ImGui::EndTabBar();
    }

    std::vector<std::string> files;
    for (const char* root : {"assets/", "samples/", "saves/"})
        for (auto& f : fs::List(root)) files.push_back(std::move(f));

    auto matches = [&](const std::string& f) {
        const std::string ext = Extension(f);
        switch (m_assetTab) {
            case 0: return ext == "glb" || ext == "gltf";
            case 1: return (ext == "png" || ext == "jpg" || ext == "jpeg") && f.rfind("samples/", 0) != 0;
            case 2: return ext == "lua";
            case 3: return ext == "wav" || ext == "mp3" || ext == "flac" || ext == "ogg";
            default: return ext == "json";
        }
    };
    const char* hints[] = {"Double-click or drag into the viewport to add.", "Drag onto a texture slot in the Inspector.",
                           "Drag onto an entity in the Hierarchy to attach.", "Click to preview; drag onto an Audio Source clip.",
                           "Double-click to open."};
    ImGui::TextDisabled("%s", hints[m_assetTab]);
    ImGui::BeginChild("files");
    for (const std::string& f : files) {
        if (!matches(f)) continue;
        ImGui::PushID(f.c_str());
        if (m_assetTab == 1) { // thumbnails for textures (loaded on demand through the cache)
            const Texture* tex = Assets::Get(Assets::LoadTexture(f));
            ImGui::Image(ImTextureID(std::uintptr_t(tex ? tex->Id() : 0)), ImVec2(24, 24));
            ImGui::SameLine();
        }
        const bool clicked = ImGui::Selectable(f.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick);
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload(kAssetPayload, f.c_str(), f.size() + 1);
            ImGui::TextUnformatted(FileName(f).c_str());
            ImGui::EndDragDropSource();
        }
        if (clicked) {
            if (m_assetTab == 3) Audio::Play(f);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !m_playing) {
                if (m_assetTab == 0) m_selected = InstantiateModel(f, SpawnPoint());
                if (m_assetTab == 4) OpenScene(f);
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
}

void Editor::DrawConsole() {
    ImGui::Begin("Console", &m_showConsole);
    if (ImGui::SmallButton("Clear")) m_log.clear();
    ImGui::Separator();
    ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (const auto& [level, text] : m_log) {
        const ImVec4 color = level >= int(LogLevel::Error) ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f)
                           : level == int(LogLevel::Warn) ? ImVec4(1.0f, 0.8f, 0.35f, 1.0f)
                                                          : ImVec4(0.8f, 0.8f, 0.82f, 1.0f);
        ImGui::TextColored(color, "%s", text.c_str());
    }
    if (m_logScrollToBottom) {
        ImGui::SetScrollHereY(1.0f);
        m_logScrollToBottom = false;
    }
    ImGui::EndChild();
    ImGui::End();
}

// ==========================================================================================
// Commands
// ==========================================================================================
int Editor::SelectionIndex() {
    if (!m_selected.Valid()) return -1;
    std::vector<Entity> all;
    CollectOrdered(m_world, all);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i] == m_selected) return int(i);
    return -1;
}

Entity Editor::EntityAtIndex(int index) {
    if (index < 0) return {};
    std::vector<Entity> all;
    CollectOrdered(m_world, all);
    return index < int(all.size()) ? all[std::size_t(index)] : Entity{};
}

void Editor::PushUndo() {
    if (m_playing) return;
    m_undo.push_back({SceneSerializer::ToJson(m_world), SelectionIndex()});
    if (m_undo.size() > kMaxUndo) m_undo.pop_front();
    m_redo.clear();
}

void Editor::Restore(const json& scene, int selectionIndex) {
    SceneSerializer::FromJson(m_world, scene);
    m_world.RefreshTransforms();
    m_selected = EntityAtIndex(selectionIndex);
    if (onSceneChanged) onSceneChanged();
}

void Editor::Undo() {
    if (m_undo.empty()) return;
    m_redo.push_back({SceneSerializer::ToJson(m_world), SelectionIndex()});
    Snapshot s = std::move(m_undo.back());
    m_undo.pop_back();
    Restore(s.scene, s.selection);
}

void Editor::Redo() {
    if (m_redo.empty()) return;
    m_undo.push_back({SceneSerializer::ToJson(m_world), SelectionIndex()});
    Snapshot s = std::move(m_redo.back());
    m_redo.pop_back();
    Restore(s.scene, s.selection);
}

void Editor::Play() {
    if (m_playing) return;
    m_playSnapshot = SceneSerializer::ToJson(m_world);
    m_playSelection = SelectionIndex();
    // Start from a freshly loaded copy, exactly as a player would get it.
    SceneSerializer::FromJson(m_world, m_playSnapshot);
    m_selected = EntityAtIndex(m_playSelection);
    if (onSceneChanged) onSceneChanged();
    m_playing = true;
    ImGui::SetWindowFocus("Viewport");
    EMBER_INFO("Play");
}

void Editor::Stop() {
    if (!m_playing) return;
    m_playing = false;
    Input::SetRelativeMouse(false);
    Restore(m_playSnapshot, m_playSelection);
    EMBER_INFO("Stop: scene restored");
}

void Editor::OnExternalSceneLoad() {
    m_selected = {};
    m_world.RefreshTransforms();
}

void Editor::DeleteSelected() {
    if (!m_selected.Valid() || m_playing) return;
    PushUndo();
    m_world.DestroyEntity(m_selected);
    // DestroyEntity is deferred to the end of World::Update, which doesn't run while editing.
    m_world.Update(0.0f);
    m_selected = {};
}

void Editor::DuplicateSelected() {
    if (!m_selected.Valid() || m_playing) return;
    PushUndo();
    const json copy = SceneSerializer::EntityToJson(m_world, m_selected);
    Entity dup = SceneSerializer::EntityFromJson(m_world, copy, m_selected.Parent());
    if (dup) {
        dup.Get<NameComponent>().name = m_selected.Name() + " copy";
        dup.Local().position += glm::vec3(1.0f, 0.0f, 0.0f);
        m_selected = dup;
    }
}

void Editor::Reparent(Entity child, Entity newParent) {
    if (!child.Valid() || child == newParent || (newParent.Valid() && IsAncestor(child, newParent))) return;
    if (child.Parent() == newParent) return;
    PushUndo();
    // Keep it where it is in the world.
    const glm::mat4 world = m_world.ComputeWorldMatrix(child);
    child.SetParent(newParent);
    const glm::mat4 local = newParent.Valid() ? glm::inverse(m_world.ComputeWorldMatrix(newParent)) * world : world;
    Transform& t = child.Local();
    glm::vec3 skew;
    glm::vec4 persp;
    glm::decompose(local, t.scale, t.rotation, t.position, skew, persp);
    t.rotation = glm::normalize(t.rotation);
}

Entity Editor::InstantiateModel(const std::string& path, glm::vec3 position) {
    auto model = Assets::LoadModel(path);
    if (!model) return {};
    PushUndo();
    Entity e = m_world.Instantiate(*model);
    const glm::vec3 extent = model->boundsMax - model->boundsMin;
    const float largest = std::max({extent.x, extent.y, extent.z});
    if (largest > 20.0f) { // a level (e.g. Sponza): leave it at the origin, life-size
        e.Local().position = glm::vec3(0.0f);
    } else {
        const float scale = largest > 0.0f && (largest < 0.2f || largest > 8.0f) ? 2.0f / largest : 1.0f; // tame tiny/huge props
        e.Local().scale = glm::vec3(scale);
        e.Local().position = position - glm::vec3(0.0f, 0.5f, 0.0f) - glm::vec3(0.0f, model->boundsMin.y * scale, 0.0f);
    }
    m_world.RefreshTransforms();
    return e;
}

Entity Editor::Create(const std::string& kind) {
    PushUndo();
    const glm::vec3 at = SpawnPoint();
    Entity e = m_world.CreateEntity(kind);
    e.Local().position = at;

    auto lit = [](const char* name, glm::vec4 color, float roughness = 0.6f) {
        auto m = Material::CreateLit(name);
        m->Set("u_BaseColor", color);
        m->Set("u_Roughness", roughness);
        return m;
    };
    if (kind == "Cube") {
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:cube:1"), lit("Cube", glm::vec4(0.8f, 0.8f, 0.82f, 1)));
    } else if (kind == "Sphere") {
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:sphere:0.5:32:16"), lit("Sphere", glm::vec4(0.8f, 0.8f, 0.82f, 1), 0.4f));
    } else if (kind == "Plane") {
        e.Local().position.y = 0.0f;
        e.Local().scale = glm::vec3(2.0f, 1.0f, 2.0f);
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:plane:10:10"), lit("Ground", glm::vec4(0.5f, 0.52f, 0.5f, 1), 0.9f));
        e.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box({5.0f, 0.01f, 5.0f})));
    } else if (kind == "Capsule") {
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:capsule:0.35:0.55:24:8"), lit("Capsule", glm::vec4(0.8f, 0.8f, 0.82f, 1)));
    } else if (kind == "Crate") {
        auto m = Material::CreateLit("Crate");
        m->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
        m->Set("u_Roughness", 0.8f);
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:cube:1"), m);
        e.Add<RigidBodyComponent>(RigidBodyComponent::Dynamic(Collider::Box(glm::vec3(0.5f)), 20.0f));
    } else if (kind == "Ball") {
        e.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:sphere:0.5:32:16"), lit("Ball", glm::vec4(0.95f, 0.45f, 0.08f, 1), 0.25f));
        auto rb = RigidBodyComponent::Dynamic(Collider::Sphere(0.5f), 8.0f);
        rb.restitution = 0.5f;
        e.Add<RigidBodyComponent>(rb);
    } else if (kind == "Point Light") {
        e.Local().position.y += 1.5f;
        e.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.85f, 0.6f}, 20.0f, 8.0f});
    } else if (kind == "Sun") {
        e.Local().position = glm::vec3(0, 10, 0);
        e.Local().rotation = glm::quatLookAt(glm::normalize(glm::vec3(-0.4f, -1.0f, -0.3f)), glm::vec3(0, 1, 0));
        e.Add<LightComponent>(LightComponent{LightComponent::Type::Directional, {1.0f, 0.93f, 0.82f}, 3.2f});
    } else if (kind == "Camera") {
        e.Local().position = m_camPos;
        e.Local().rotation = glm::quat_cast(glm::inverse(EditorView()));
        // Only become the game camera if there isn't one yet.
        e.Add<CameraComponent>().primary = !m_world.PrimaryCamera();
    } else if (kind == "Player") {
        e.Local().position.y = std::max(0.0f, at.y - 0.5f);
        e.Get<NameComponent>().name = "Player";
        auto& cc = e.Add<CharacterControllerComponent>();
        auto& move = e.AddScript<CharacterMovement>();
        glm::vec3 cameraOffset{0.0f, 1.5f, 0.0f};
        auto fox = Assets::LoadModel("assets/models/Fox.glb");
        if (fox && !fox->animations.empty()) {
            // An animated fox: idle / walk / run blended by speed (CharacterMovement feeds it).
            Entity model = m_world.Instantiate(*fox, "FoxModel", e);
            model.Local().scale = glm::vec3(0.01f);
            model.Local().rotation = glm::angleAxis(glm::pi<float>(), glm::vec3(0, 1, 0));
            auto& anim = model.Get<AnimatorComponent>();
            anim.clip = "Survey";
            anim.blendSpace = {{"Survey", 0.0f}, {"Walk", 1.6f}, {"Run", 6.0f}};
            cc.height = 1.2f;
            cc.radius = 0.35f;
            move.walkSpeed = 2.0f;
            move.runSpeed = 6.5f;
            cameraOffset = {0.0f, 0.7f, 0.0f};
        } else {
            Entity body = m_world.CreateEntity("PlayerBody", e);
            body.Local().position = {0.0f, 0.9f, 0.0f};
            body.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:capsule:0.35:0.55:24:8"),
                                            lit("PlayerBody", glm::vec4(0.15f, 0.45f, 0.9f, 1), 0.4f));
        }
        // A third-person camera that follows the player (it becomes the game camera).
        for (auto [ce, cam] : m_world.Registry().view<CameraComponent>().each()) cam.primary = false;
        Entity cam = m_world.CreateEntity("Camera");
        cam.Add<CameraComponent>();
        auto& tp = cam.AddScript<ThirdPersonCamera>(e);
        tp.targetOffset = cameraOffset;
        tp.distance = cameraOffset.y < 1.0f ? 4.0f : 6.0f;
    } else if (kind == "Brazier") {
        e.Local().position.y = std::max(0.0f, at.y - 0.5f);
        Entity pillar = m_world.CreateEntity("Pillar", e);
        pillar.Local().position = {0.0f, 0.45f, 0.0f};
        pillar.Local().scale = {0.4f, 0.9f, 0.4f};
        pillar.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:cube:1"), lit("BrazierStone", glm::vec4(0.42f, 0.4f, 0.37f, 1), 0.9f));
        pillar.Add<RigidBodyComponent>(RigidBodyComponent::Static(Collider::Box(glm::vec3(0.5f))));
        Entity bowl = m_world.CreateEntity("Bowl", e);
        bowl.Local().position = {0.0f, 0.95f, 0.0f};
        bowl.Local().scale = {0.7f, 0.12f, 0.7f};
        auto iron = lit("BrazierIron", glm::vec4(0.08f, 0.07f, 0.07f, 1), 0.5f);
        iron->Set("u_Metallic", 0.8f);
        bowl.Add<MeshRendererComponent>(Assets::LoadMesh("builtin:cube:1"), iron);
        Entity fire = m_world.CreateEntity("Fire", e);
        fire.Local().position = {0.0f, 1.05f, 0.0f};
        fire.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
        fire.Add<LightComponent>(LightComponent{LightComponent::Type::Point, {1.0f, 0.55f, 0.22f}, 14.0f, 7.0f, 0.45f});
        fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 0.7f, true);
        Entity sparks = m_world.CreateEntity("Sparks", fire);
        sparks.Add<ParticleEmitterComponent>(ParticlePreset("Sparks"));
        Entity smoke = m_world.CreateEntity("Smoke", fire);
        smoke.Local().position = {0.0f, 0.5f, 0.0f};
        smoke.Add<ParticleEmitterComponent>(ParticlePreset("Smoke"));
    } else if (kind.rfind("fx:", 0) == 0) {
        const std::string preset = kind.substr(3);
        e.Get<NameComponent>().name = preset;
        e.Local().position.y = std::max(0.2f, at.y);
        e.Add<ParticleEmitterComponent>(ParticlePreset(preset));
        if (preset == "Dust") e.Get<ParticleEmitterComponent>().emitting = true, e.Get<ParticleEmitterComponent>().rate = 12.0f;
    }
    m_world.RefreshTransforms();
    m_selected = e;
    return e;
}

void Editor::NewScene() {
    PushUndo();
    m_world.Clear();
    m_world.environment = {};
    m_scenePath = "saves/new_scene.json";
    // A starting point: ground, sun, and a camera.
    Entity sun = Create("Sun");
    (void)sun;
    Entity ground = Create("Plane");
    ground.Local().position = glm::vec3(0.0f);
    ground.Local().scale = glm::vec3(6.0f, 1.0f, 6.0f);
    ground.Get<NameComponent>().name = "Ground";
    m_undo.pop_back(); // the Create calls above pushed snapshots of the half-built scene
    m_undo.pop_back();
    m_camPos = {0.0f, 6.0f, 16.0f};
    m_camYaw = -90.0f;
    m_camPitch = -20.0f;
    m_selected = {};
    if (onSceneChanged) onSceneChanged();
    EMBER_INFO("New scene. Add things from the Create menu, then press Play.");
}

void Editor::SaveScene(const std::string& path) {
    if (SceneSerializer::Save(m_world, path)) m_scenePath = path;
}

void Editor::OpenScene(const std::string& path) {
    PushUndo();
    if (SceneSerializer::Load(m_world, path)) {
        m_scenePath = path;
        m_selected = {};
        m_world.RefreshTransforms();
        if (onSceneChanged) onSceneChanged();
    }
}

} // namespace ember
