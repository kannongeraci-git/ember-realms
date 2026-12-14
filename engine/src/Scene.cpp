#include "ember/Scene.h"
#include "ember/Material.h"
#include "ember/Mesh.h"
#include "ember/Renderer.h"

#include <algorithm>

namespace ember {

SceneNode& SceneNode::AddChild(std::string childName) {
    auto child = std::make_unique<SceneNode>(std::move(childName));
    child->m_parent = this;
    m_children.push_back(std::move(child));
    return *m_children.back();
}

void SceneNode::RemoveChild(SceneNode& child) {
    std::erase_if(m_children, [&](const std::unique_ptr<SceneNode>& c) { return c.get() == &child; });
}

SceneNode* SceneNode::Find(std::string_view nodeName) {
    if (name == nodeName) return this;
    for (auto& c : m_children)
        if (SceneNode* found = c->Find(nodeName)) return found;
    return nullptr;
}

void SceneNode::FindAll(std::string_view nodeName, std::vector<SceneNode*>& out) {
    if (name == nodeName) out.push_back(this);
    for (auto& c : m_children) c->FindAll(nodeName, out);
}

void SceneNode::ForEach(const std::function<void(SceneNode&)>& fn) {
    fn(*this);
    for (auto& c : m_children) c->ForEach(fn);
}

void SceneNode::UpdateWorld(const glm::mat4& parentWorld) {
    m_world = parentWorld * transform.Matrix();
    for (auto& c : m_children) c->UpdateWorld(m_world);
}

void Scene::Update() { m_root.UpdateWorld(glm::mat4(1.0f)); }

void Scene::Gather(SceneNode& node) {
    if (!node.visible) return;
    ++m_stats.nodes;
    for (const Renderable& r : node.renderables) {
        if (!r.mesh || !r.material) continue;
        m_drawList.push_back({r.mesh.get(), r.material.get(), &node.WorldMatrix(), r.material->state.alphaTested});
    }
    for (auto& c : node.Children()) Gather(*c);
}

void Scene::Render() {
    m_drawList.clear();
    m_stats = {};
    Gather(m_root);
    m_stats.renderables = static_cast<unsigned>(m_drawList.size());

    // Opaque first, alpha-tested after (so the depth buffer rejects hidden pixels early),
    // and grouped by material so each material is bound once.
    std::stable_sort(m_drawList.begin(), m_drawList.end(), [](const DrawItem& a, const DrawItem& b) {
        if (a.alphaTested != b.alphaTested) return !a.alphaTested;
        return a.material < b.material;
    });

    for (const DrawItem& item : m_drawList) Renderer::Draw(*item.mesh, *item.material, *item.world);
}

void Scene::Clear() {
    while (!m_root.Children().empty()) m_root.RemoveChild(*m_root.Children().back());
}

} // namespace ember
