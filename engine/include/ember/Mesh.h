#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ember {

struct Vertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 tangent{0.0f}; // xyz = tangent, w = bitangent sign (+1/-1); w == 0 means "compute it"
};

// Skinned meshes: which bones (up to four) move each vertex, and how much.
struct SkinVertex {
    glm::vec4 joints{0.0f};  // bone indices (stored as floats)
    glm::vec4 weights{0.0f}; // sum to 1
};

// GPU-resident indexed triangle mesh (VAO + VBO + EBO).
// Attribute layout: 0 = position, 1 = normal, 2 = uv, 3 = tangent,
//                   4..10 = per-instance data streamed by the Renderer (model + normal matrix),
//                   11 = joints, 12 = weights (skinned meshes only).
class Mesh {
public:
    // Tangents are generated automatically when the vertices don't provide them (tangent.w == 0).
    Mesh(std::vector<Vertex> vertices, const std::vector<std::uint32_t>& indices,
         const std::vector<SkinVertex>* skin = nullptr);
    bool Skinned() const { return m_skinVbo != 0; }

    // Per-vertex tangents from UVs (needed for normal mapping). Normals must already be set.
    static void ComputeTangents(std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices);
    ~Mesh();

    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    // Draws `instanceCount` copies; the instance data must already be in the Renderer's instance buffer
    // starting at `firstInstance`.
    void DrawInstanced(std::uint32_t instanceCount, std::uint32_t firstInstance) const;

    std::uint32_t IndexCount() const { return m_indexCount; }
    unsigned Vao() const { return m_vao; }

    // Local-space bounds (used for frustum culling).
    glm::vec3 BoundsMin() const { return m_boundsMin; }
    glm::vec3 BoundsMax() const { return m_boundsMax; }
    glm::vec3 BoundsCenter() const { return (m_boundsMin + m_boundsMax) * 0.5f; }
    float BoundsRadius() const { return glm::length(m_boundsMax - m_boundsMin) * 0.5f; }

    // How to recreate this mesh: "builtin:cube:1", "builtin:sphere:0.5:32:16"... or "" (models, custom).
    const std::string& Source() const { return m_source; }
    void SetSource(std::string source) { m_source = std::move(source); }

    // CPU copies of the geometry (used for physics mesh colliders).
    const std::vector<glm::vec3>& CpuPositions() const { return m_cpuPositions; }
    const std::vector<std::uint32_t>& CpuIndices() const { return m_cpuIndices; }

    // Built-in primitives
    static std::unique_ptr<Mesh> Cube(float size = 1.0f);
    static std::unique_ptr<Mesh> Plane(float size = 10.0f, float uvRepeat = 10.0f);
    static std::unique_ptr<Mesh> Sphere(float radius = 0.5f, int segments = 32, int rings = 16);
    // Capsule along Y, centred on the origin: total height = 2 * (halfHeight + radius).
    static std::unique_ptr<Mesh> Capsule(float radius = 0.35f, float halfHeight = 0.55f, int segments = 24, int rings = 8);

private:
    unsigned int m_vao = 0, m_vbo = 0, m_ebo = 0, m_skinVbo = 0;
    std::uint32_t m_indexCount = 0;
    glm::vec3 m_boundsMin{0.0f}, m_boundsMax{0.0f};
    std::vector<glm::vec3> m_cpuPositions;
    std::vector<std::uint32_t> m_cpuIndices;
    std::string m_source;
};

} // namespace ember
