#include "ember/Mesh.h"
#include "ember/Renderer.h"

#include <glad/gl.h>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>

namespace ember {

void Mesh::ComputeTangents(std::vector<Vertex>& v, const std::vector<std::uint32_t>& idx) {
    std::vector<glm::vec3> tan(v.size(), glm::vec3(0.0f)), bit(v.size(), glm::vec3(0.0f));
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
        const std::uint32_t a = idx[i], b = idx[i + 1], c = idx[i + 2];
        const glm::vec3 e1 = v[b].position - v[a].position, e2 = v[c].position - v[a].position;
        const glm::vec2 d1 = v[b].uv - v[a].uv, d2 = v[c].uv - v[a].uv;
        const float det = d1.x * d2.y - d2.x * d1.y;
        if (std::abs(det) < 1e-12f) continue; // degenerate UVs
        const float r = 1.0f / det;
        const glm::vec3 t = (e1 * d2.y - e2 * d1.y) * r; // area-weighted by not normalising
        const glm::vec3 bt = (e2 * d1.x - e1 * d2.x) * r;
        for (std::uint32_t k : {a, b, c}) {
            tan[k] += t;
            bit[k] += bt;
        }
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        const glm::vec3 n = v[i].normal;
        glm::vec3 t = tan[i] - n * glm::dot(n, tan[i]); // Gram-Schmidt: make it perpendicular to the normal
        if (glm::dot(t, t) < 1e-12f) { // no usable UVs: any perpendicular will do
            t = glm::cross(n, std::abs(n.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
        }
        t = glm::normalize(t);
        const float sign = glm::dot(glm::cross(n, t), bit[i]) < 0.0f ? -1.0f : 1.0f;
        v[i].tangent = glm::vec4(t, sign);
    }
}

Mesh::Mesh(std::vector<Vertex> vertices, const std::vector<std::uint32_t>& indices, const std::vector<SkinVertex>* skin)
    : m_indexCount(static_cast<std::uint32_t>(indices.size())) {
    if (std::any_of(vertices.begin(), vertices.end(), [](const Vertex& v) { return v.tangent.w == 0.0f; }))
        ComputeTangents(vertices, indices);

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_ebo);

    glBindVertexArray(m_vao);

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indices.size() * sizeof(std::uint32_t)), indices.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<void*>(offsetof(Vertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<void*>(offsetof(Vertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, uv)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<void*>(offsetof(Vertex, tangent)));

    if (skin && skin->size() == vertices.size()) {
        glGenBuffers(1, &m_skinVbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_skinVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(skin->size() * sizeof(SkinVertex)), skin->data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(11);
        glVertexAttribPointer(11, 4, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), reinterpret_cast<void*>(offsetof(SkinVertex, joints)));
        glEnableVertexAttribArray(12);
        glVertexAttribPointer(12, 4, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), reinterpret_cast<void*>(offsetof(SkinVertex, weights)));
    }

    Renderer::BindInstanceAttributes(); // per-instance matrices come from the renderer's shared buffer

    glBindVertexArray(0);

    m_cpuIndices = indices;
    m_cpuPositions.reserve(vertices.size());
    for (const Vertex& v : vertices) m_cpuPositions.push_back(v.position);

    if (!vertices.empty()) {
        m_boundsMin = m_boundsMax = vertices[0].position;
        for (const Vertex& v : vertices) {
            m_boundsMin = glm::min(m_boundsMin, v.position);
            m_boundsMax = glm::max(m_boundsMax, v.position);
        }
    }
}

Mesh::~Mesh() {
    glDeleteBuffers(1, &m_ebo);
    glDeleteBuffers(1, &m_vbo);
    if (m_skinVbo) glDeleteBuffers(1, &m_skinVbo);
    glDeleteVertexArrays(1, &m_vao);
}

void Mesh::DrawInstanced(std::uint32_t instanceCount, std::uint32_t firstInstance) const {
    glBindVertexArray(m_vao);
    // OpenGL 4.1 has no baseInstance parameter, so re-point the instance attributes at this batch.
    Renderer::BindInstanceAttributes(firstInstance);
    glDrawElementsInstanced(GL_TRIANGLES, GLsizei(m_indexCount), GL_UNSIGNED_INT, nullptr, GLsizei(instanceCount));
}

std::unique_ptr<Mesh> Mesh::Cube(float size) {
    const float h = size * 0.5f;
    // One face = 4 vertices with its own normal, so lighting has hard edges.
    struct Face { glm::vec3 n, u, v; };
    const Face faces[6] = {
        {{ 0, 0, 1}, { 1, 0, 0}, {0, 1, 0}},  // +Z
        {{ 0, 0,-1}, {-1, 0, 0}, {0, 1, 0}},  // -Z
        {{ 1, 0, 0}, { 0, 0,-1}, {0, 1, 0}},  // +X
        {{-1, 0, 0}, { 0, 0, 1}, {0, 1, 0}},  // -X
        {{ 0, 1, 0}, { 1, 0, 0}, {0, 0,-1}},  // +Y
        {{ 0,-1, 0}, { 1, 0, 0}, {0, 0, 1}},  // -Y
    };

    std::vector<Vertex> verts;
    std::vector<std::uint32_t> idx;
    for (const Face& f : faces) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        const glm::vec3 c = f.n * h;
        verts.push_back({c - f.u * h - f.v * h, f.n, {0, 0}, {}});
        verts.push_back({c + f.u * h - f.v * h, f.n, {1, 0}});
        verts.push_back({c + f.u * h + f.v * h, f.n, {1, 1}});
        verts.push_back({c - f.u * h + f.v * h, f.n, {0, 1}});
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    auto mesh = std::make_unique<Mesh>(verts, idx);
    mesh->SetSource(std::format("builtin:cube:{}", size));
    return mesh;
}

std::unique_ptr<Mesh> Mesh::Plane(float size, float uvRepeat) {
    const float h = size * 0.5f;
    const glm::vec3 n{0, 1, 0};
    std::vector<Vertex> verts = {
        {{-h, 0,  h}, n, {0, 0}},
        {{ h, 0,  h}, n, {uvRepeat, 0}},
        {{ h, 0, -h}, n, {uvRepeat, uvRepeat}},
        {{-h, 0, -h}, n, {0, uvRepeat}},
    };
    std::vector<std::uint32_t> idx = {0, 1, 2, 0, 2, 3};
    auto mesh = std::make_unique<Mesh>(verts, idx);
    mesh->SetSource(std::format("builtin:plane:{}:{}", size, uvRepeat));
    return mesh;
}

std::unique_ptr<Mesh> Mesh::Sphere(float radius, int segments, int rings) {
    std::vector<Vertex> verts;
    std::vector<std::uint32_t> idx;
    for (int r = 0; r <= rings; ++r) {
        const float v = float(r) / float(rings);
        const float phi = v * glm::pi<float>();
        for (int s = 0; s <= segments; ++s) {
            const float u = float(s) / float(segments);
            const float theta = u * glm::two_pi<float>();
            const glm::vec3 n{std::cos(theta) * std::sin(phi), std::cos(phi), std::sin(theta) * std::sin(phi)};
            verts.push_back({n * radius, n, {u, 1.0f - v}});
        }
    }
    const int stride = segments + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto a = std::uint32_t(r * stride + s);
            const auto b = std::uint32_t((r + 1) * stride + s);
            idx.insert(idx.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    auto mesh = std::make_unique<Mesh>(verts, idx);
    mesh->SetSource(std::format("builtin:sphere:{}:{}:{}", radius, segments, rings));
    return mesh;
}

std::unique_ptr<Mesh> Mesh::Capsule(float radius, float halfHeight, int segments, int rings) {
    // A sphere split at the equator, with the two halves pushed apart by halfHeight.
    std::vector<Vertex> verts;
    std::vector<std::uint32_t> idx;
    const int totalRings = rings * 2 + 1; // top hemisphere, the cylinder seam, bottom hemisphere
    for (int r = 0; r <= totalRings; ++r) {
        const bool top = r <= rings;
        const float v = top ? float(r) / float(rings * 2) : float(r - 1) / float(rings * 2);
        const float phi = v * glm::pi<float>();
        const float yOffset = top ? halfHeight : -halfHeight;
        for (int s = 0; s <= segments; ++s) {
            const float u = float(s) / float(segments);
            const float theta = u * glm::two_pi<float>();
            const glm::vec3 n{std::cos(theta) * std::sin(phi), std::cos(phi), std::sin(theta) * std::sin(phi)};
            const float totalHeight = 2.0f * (halfHeight + radius);
            const glm::vec3 p = n * radius + glm::vec3(0.0f, yOffset, 0.0f);
            verts.push_back({p, n, {u, (p.y + halfHeight + radius) / totalHeight}, {}});
        }
    }
    const int stride = segments + 1;
    for (int r = 0; r < totalRings; ++r)
        for (int s = 0; s < segments; ++s) {
            const auto a = std::uint32_t(r * stride + s);
            const auto b = std::uint32_t((r + 1) * stride + s);
            idx.insert(idx.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    auto mesh = std::make_unique<Mesh>(verts, idx);
    mesh->SetSource(std::format("builtin:capsule:{}:{}:{}:{}", radius, halfHeight, segments, rings));
    return mesh;
}

} // namespace ember
