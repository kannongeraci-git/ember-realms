#pragma once
// Scene graph: a tree of nodes. Each node has a local Transform relative to its parent,
// so moving a parent moves everything attached to it (truck -> wheels, pivot -> orbiting ducks).
//
//   Scene scene;
//   SceneNode& truck = model->Instantiate(scene.Root(), "Truck");
//   truck.transform.position = {0, 0, 5};
//   truck.Find("Wheels")->transform.Rotate(angle, {0, 1, 0});
//   scene.Update();   // computes world matrices top-down
//   scene.Render();   // draws every mesh, sorted by material

#include "ember/Transform.h"

#include <glm/glm.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

class Mesh;
class Material;

// One drawable piece: a mesh drawn with a material. Meshes and materials are shared.
struct Renderable {
    std::shared_ptr<Mesh> mesh;
    std::shared_ptr<Material> material;
};

class SceneNode {
public:
    explicit SceneNode(std::string name = "node") : name(std::move(name)) {}

    SceneNode(const SceneNode&) = delete;
    SceneNode& operator=(const SceneNode&) = delete;

    std::string name;
    Transform transform;               // local, relative to the parent
    std::vector<Renderable> renderables;
    bool visible = true;               // hides this node and its children

    SceneNode& AddChild(std::string childName = "node");
    void RemoveChild(SceneNode& child);

    SceneNode* Parent() const { return m_parent; }
    const std::vector<std::unique_ptr<SceneNode>>& Children() const { return m_children; }

    // Depth-first search by exact name, including this node.
    SceneNode* Find(std::string_view nodeName);
    void FindAll(std::string_view nodeName, std::vector<SceneNode*>& out);
    void ForEach(const std::function<void(SceneNode&)>& fn);

    // Valid after Scene::Update().
    const glm::mat4& WorldMatrix() const { return m_world; }
    glm::vec3 WorldPosition() const { return glm::vec3(m_world[3]); }

    void UpdateWorld(const glm::mat4& parentWorld);

private:
    SceneNode* m_parent = nullptr;
    std::vector<std::unique_ptr<SceneNode>> m_children;
    glm::mat4 m_world{1.0f};
};

struct SceneStats {
    unsigned nodes = 0;
    unsigned renderables = 0;
};

class Scene {
public:
    Scene() : m_root("Root") {}

    SceneNode& Root() { return m_root; }
    SceneNode* Find(std::string_view name) { return m_root.Find(name); }

    void Update();  // recompute world matrices (call once per frame before Render)
    void Render();  // gathers visible renderables, sorts by material, submits to Renderer
    void Clear();   // removes every node under the root

    const SceneStats& Stats() const { return m_stats; }

private:
    struct DrawItem {
        const Mesh* mesh;
        const Material* material;
        const glm::mat4* world;
        bool alphaTested;
    };
    void Gather(SceneNode& node);

    SceneNode m_root;
    std::vector<DrawItem> m_drawList;
    SceneStats m_stats;
};

} // namespace ember
