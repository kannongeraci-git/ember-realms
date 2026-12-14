#include "ember/Renderer.h"
#include "ember/Assets.h"
#include "ember/Log.h"
#include "ember/Material.h"
#include "ember/Mesh.h"
#include "ember/Profiler.h"
#include "ember/Shader.h"
#include "ember/Texture.h"

#include <glad/gl.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>

namespace ember {

namespace {

constexpr int kShadowUnit = 10; // texture unit reserved for the shadow map (materials use 0..6)

// What the GPU receives per drawn object (attributes 4..10 in lit.vert).
struct InstanceData {
    glm::mat4 model;
    glm::vec4 normal0, normal1, normal2; // inverse-transpose of mat3(model), padded to vec4 columns
};
static_assert(sizeof(InstanceData) == 112);

struct QueueItem {
    const Material* material;
    const Mesh* mesh;
    int skin; // bone palette index, -1 = not skinned
    bool alphaTested;
    bool visible;           // inside the camera frustum
    std::uint32_t instance; // index into g_instances
    glm::vec4 sphere;       // world-space bounding sphere (xyz, radius)
};

struct Batch {
    const Material* material;
    const Mesh* mesh;
    int skin;
    std::uint32_t first, count;             // all instances (shadow pass)
    std::uint32_t visibleFirst, visibleCount; // the visible sub-range (main pass)
};

// --- state -----------------------------------------------------------------------------
RenderStats g_stats, g_lastStats;
SceneData g_scene;
std::array<glm::vec4, 6> g_frustum{};
bool g_cullingEnabled = true;
bool g_cullFaceEnabled = true;
bool g_wireframe = false;
int g_width = 1, g_height = 1;

std::vector<QueueItem> g_queue;
std::vector<InstanceData> g_instances, g_upload;
std::vector<Batch> g_batches;
GLuint g_instanceVbo = 0;
std::size_t g_instanceCapacity = 0;

GLuint g_hdrFbo = 0, g_hdrColor = 0, g_hdrDepth = 0;
GLuint g_outFbo = 0, g_outColor = 0; // display-ready (tone-mapped) image, when rendering to a texture
bool g_outputToTexture = false;
GLuint g_capFbo = 0, g_capColor = 0; // the off-screen capture (SetCapture)
int g_capW = 0, g_capH = 0;
bool g_capture = false;
GLuint g_shadowFbo = 0, g_shadowTex = 0;
int g_shadowSize = 4096;
glm::mat4 g_lightViewProj{1.0f};
float g_shadowTexelWorld = 0.0f;
bool g_shadowsThisFrame = false;

GLuint g_emptyVao = 0; // core profile needs a VAO bound even for attribute-less draws
Handle<Shader> g_shadowShader, g_skyShader, g_tonemapShader, g_particleShader;

// Skinning: every skinned draw gets a 128-matrix slot in one uniform buffer, bound by range.
constexpr int kBonesPerSlot = 128;
constexpr GLsizeiptr kBoneSlotBytes = GLsizeiptr(kBonesPerSlot * sizeof(glm::mat4)); // 8 KB
std::vector<glm::mat4> g_bones;
GLuint g_boneUbo = 0;
std::size_t g_boneUboCapacity = 0;

// Particles
struct ParticleBatch {
    std::size_t first, count;
    bool additive;
    float distance;
};
std::vector<ParticleInstance> g_particles;
std::vector<ParticleBatch> g_particleBatches;
GLuint g_particleVao = 0, g_particleVbo = 0;
std::size_t g_particleCapacity = 0;

// --- helpers ---------------------------------------------------------------------------
// (Done on every bind: cheap, and survives shader hot reload, which can reuse program ids.)
void BindBoneBlock(Shader& s) {
    const GLuint block = glGetUniformBlockIndex(s.Id(), "Bones");
    if (block != GL_INVALID_INDEX) glUniformBlockBinding(s.Id(), block, 0);
}

// Points the "Bones" block at this draw's palette, or turns skinning off.
void SetSkin(Shader& s, int skin) {
    if (skin >= 0) {
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_boneUbo, GLintptr(skin) * kBoneSlotBytes, kBoneSlotBytes);
        s.Set("u_Skinned", 1);
    } else {
        s.Set("u_Skinned", 0);
    }
}

void UploadBones() {
    if (g_bones.empty()) return;
    glBindBuffer(GL_UNIFORM_BUFFER, g_boneUbo);
    const std::size_t bytes = g_bones.size() * sizeof(glm::mat4);
    if (bytes > g_boneUboCapacity) g_boneUboCapacity = std::max<std::size_t>(bytes * 2, std::size_t(kBoneSlotBytes) * 8);
    glBufferData(GL_UNIFORM_BUFFER, GLsizeiptr(g_boneUboCapacity), nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, GLsizeiptr(bytes), g_bones.data());
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
}

void SetFaceCulling(bool enabled) {
    if (enabled == g_cullFaceEnabled) return;
    if (enabled) glEnable(GL_CULL_FACE);
    else glDisable(GL_CULL_FACE);
    g_cullFaceEnabled = enabled;
}

void ExtractFrustum(const glm::mat4& m) { // Gribb & Hartmann
    const glm::mat4 t = glm::transpose(m);
    g_frustum = {t[3] + t[0], t[3] - t[0], t[3] + t[1], t[3] - t[1], t[3] + t[2], t[3] - t[2]};
    for (auto& p : g_frustum) p /= glm::length(glm::vec3(p));
}

bool SphereVisible(const glm::vec4& s) {
    for (const auto& p : g_frustum)
        if (glm::dot(glm::vec3(p), glm::vec3(s)) + p.w < -s.w) return false;
    return true;
}

void CreateHdrTarget() {
    if (g_hdrFbo) {
        glDeleteFramebuffers(1, &g_hdrFbo);
        glDeleteTextures(1, &g_hdrColor);
        glDeleteRenderbuffers(1, &g_hdrDepth);
    }
    glGenTextures(1, &g_hdrColor);
    glBindTexture(GL_TEXTURE_2D, g_hdrColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, g_width, g_height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenRenderbuffers(1, &g_hdrDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, g_hdrDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, g_width, g_height);

    glGenFramebuffers(1, &g_hdrFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_hdrFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_hdrColor, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_hdrDepth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) EMBER_ERROR("HDR framebuffer incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void CreateOutputTarget() {
    if (g_outFbo) {
        glDeleteFramebuffers(1, &g_outFbo);
        glDeleteTextures(1, &g_outColor);
        g_outFbo = g_outColor = 0;
    }
    if (!g_outputToTexture) return;
    glGenTextures(1, &g_outColor);
    glBindTexture(GL_TEXTURE_2D, g_outColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_width, g_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &g_outFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_outFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_outColor, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) EMBER_ERROR("Output framebuffer incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void CreateShadowTarget() {
    if (g_shadowFbo) {
        glDeleteFramebuffers(1, &g_shadowFbo);
        glDeleteTextures(1, &g_shadowTex);
    }
    glGenTextures(1, &g_shadowTex);
    glBindTexture(GL_TEXTURE_2D, g_shadowTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, g_shadowSize, g_shadowSize, 0, GL_DEPTH_COMPONENT, GL_FLOAT,
                 nullptr);
    // Hardware depth comparison + bilinear filtering = 2x2 PCF per lookup for free.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);

    glGenFramebuffers(1, &g_shadowFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_shadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_shadowTex, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) EMBER_ERROR("Shadow framebuffer incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Fits an orthographic "sun camera" around the part of the view frustum that gets shadows.
// A bounding sphere (instead of a tight box) keeps the size constant as the camera turns, and
// snapping to whole texels stops shadow edges from shimmering as the camera moves.
void ComputeLightMatrix() {
    const glm::vec3 L = glm::normalize(g_scene.lightDirection);
    const glm::mat4 invView = glm::inverse(g_scene.view);
    const float tanX = 1.0f / g_scene.projection[0][0], tanY = 1.0f / g_scene.projection[1][1];
    const float p22 = g_scene.projection[2][2], p32 = g_scene.projection[3][2];
    const float camNear = p32 / (p22 - 1.0f), camFar = p32 / (p22 + 1.0f);
    const float sliceFar = std::min(g_scene.shadowDistance, camFar);

    glm::vec3 corners[8];
    int k = 0;
    for (float z : {camNear, sliceFar})
        for (float sx : {-1.0f, 1.0f})
            for (float sy : {-1.0f, 1.0f})
                corners[k++] = glm::vec3(invView * glm::vec4(sx * tanX * z, sy * tanY * z, -z, 1.0f));
    glm::vec3 center(0.0f);
    for (const auto& c : corners) center += c / 8.0f;
    float radius = 0.0f;
    for (const auto& c : corners) radius = std::max(radius, glm::length(c - center));
    radius = std::ceil(radius * 16.0f) / 16.0f; // quantise so tiny float changes don't resize the map

    const glm::vec3 up = std::abs(L.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    glm::mat4 lightView = glm::lookAt(center - L * radius, center, up);

    // Depth range: cover every caster that could throw a shadow into the sphere, not just the sphere.
    float minZ = -2.0f * radius, maxZ = 0.0f; // light-view z (negative = in front)
    for (const QueueItem& q : g_queue) {
        const glm::vec3 c = glm::vec3(lightView * glm::vec4(glm::vec3(q.sphere), 1.0f));
        if (std::abs(c.x) > radius + q.sphere.w || std::abs(c.y) > radius + q.sphere.w) continue;
        minZ = std::min(minZ, c.z - q.sphere.w);
        maxZ = std::max(maxZ, c.z + q.sphere.w);
    }
    glm::mat4 lightProj = glm::ortho(-radius, radius, -radius, radius, -maxZ - 1.0f, -minZ + 1.0f);

    // Texel snapping
    const glm::mat4 vp = lightProj * lightView;
    glm::vec2 origin = glm::vec2(vp * glm::vec4(0, 0, 0, 1)) * (float(g_shadowSize) * 0.5f);
    const glm::vec2 offset = (glm::round(origin) - origin) * (2.0f / float(g_shadowSize));
    lightProj[3][0] += offset.x;
    lightProj[3][1] += offset.y;

    g_lightViewProj = lightProj * lightView;
    g_shadowTexelWorld = 2.0f * radius / float(g_shadowSize);
}

void UploadScene(Shader& s) {
    s.Set("u_ViewProjection", g_scene.projection * g_scene.view);
    s.Set("u_CameraPos", g_scene.cameraPosition);
    s.Set("u_LightDir", glm::normalize(g_scene.lightDirection));
    s.Set("u_LightColor", g_scene.lightColor);
    s.Set("u_SkyZenith", g_scene.skyZenith);
    s.Set("u_SkyHorizon", g_scene.skyHorizon);
    s.Set("u_GroundColor", g_scene.groundColor);
    s.Set("u_AmbientIntensity", g_scene.ambientIntensity);
    s.Set("u_FogDensity", g_scene.fogDensity);

    const int count = std::min<int>(int(g_scene.pointLights.size()), Renderer::kMaxPointLights);
    s.Set("u_PointLightCount", count);
    for (int i = 0; i < count; ++i) {
        const PointLight& l = g_scene.pointLights[std::size_t(i)];
        s.Set(std::format("u_PointLightPos[{}]", i), l.position);
        s.Set(std::format("u_PointLightColor[{}]", i), l.color);
        s.Set(std::format("u_PointLightRange[{}]", i), l.range);
    }

    glActiveTexture(GL_TEXTURE0 + kShadowUnit);
    glBindTexture(GL_TEXTURE_2D, g_shadowTex);
    s.Set("u_ShadowMap", kShadowUnit);
    s.Set("u_ShadowsEnabled", g_shadowsThisFrame ? 1 : 0);
    s.Set("u_LightViewProj", g_lightViewProj);
    s.Set("u_ShadowTexel", 1.0f / float(g_shadowSize));
    s.Set("u_ShadowNormalBias", g_shadowTexelWorld * 1.5f);
    s.Set("u_ShadowDistance", g_scene.shadowDistance);
}

void UploadInstances() {
    g_upload.resize(g_queue.size());
    for (std::size_t i = 0; i < g_queue.size(); ++i) g_upload[i] = g_instances[g_queue[i].instance];

    glBindBuffer(GL_ARRAY_BUFFER, g_instanceVbo);
    if (g_upload.size() > g_instanceCapacity) g_instanceCapacity = std::max<std::size_t>(g_upload.size() * 2, 1024);
    // Re-specifying the buffer "orphans" last frame's storage so the GPU never stalls on it.
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(g_instanceCapacity * sizeof(InstanceData)), nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(g_upload.size() * sizeof(InstanceData)), g_upload.data());
}

void BuildBatches() {
    // Opaque before alpha-tested, grouped by material then mesh; visible items first in each group.
    std::sort(g_queue.begin(), g_queue.end(), [](const QueueItem& a, const QueueItem& b) {
        if (a.alphaTested != b.alphaTested) return !a.alphaTested;
        if (a.material != b.material) return a.material < b.material;
        if (a.mesh != b.mesh) return a.mesh < b.mesh;
        if (a.skin != b.skin) return a.skin < b.skin; // each skinned object is its own batch
        return a.visible > b.visible;
    });
    g_batches.clear();
    for (std::size_t i = 0; i < g_queue.size();) {
        std::size_t end = i + 1;
        while (end < g_queue.size() && g_queue[end].material == g_queue[i].material && g_queue[end].mesh == g_queue[i].mesh &&
               g_queue[i].skin < 0 && g_queue[end].skin < 0)
            ++end;
        std::uint32_t visible = 0;
        while (i + visible < end && g_queue[i + visible].visible) ++visible;
        g_batches.push_back({g_queue[i].material, g_queue[i].mesh, g_queue[i].skin, std::uint32_t(i),
                             std::uint32_t(end - i), std::uint32_t(i), visible});
        i = end;
    }
}

void ShadowPass() {
    Shader* shader = Assets::Get(g_shadowShader);
    if (!shader) return;
    EMBER_PROFILE_SCOPE("Shadow pass");
    glBindFramebuffer(GL_FRAMEBUFFER, g_shadowFbo);
    glViewport(0, 0, g_shadowSize, g_shadowSize);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 3.0f); // slope-scaled depth bias against "shadow acne"
    SetFaceCulling(false);       // thin and double-sided geometry must cast too

    shader->Bind();
    BindBoneBlock(*shader);
    shader->Set("u_LightViewProj", g_lightViewProj);
    const Material* bound = nullptr;
    int lastSkin = -2;
    for (const Batch& b : g_batches) {
        if (b.skin != lastSkin) {
            SetSkin(*shader, b.skin);
            lastSkin = b.skin;
        }
        if (b.material != bound) {
            bound = b.material;
            const auto* cutoff = b.material->GetParam("u_AlphaCutoff");
            const float alpha = cutoff ? std::get<float>(*cutoff) : 0.0f;
            shader->Set("u_AlphaCutoff", alpha);
            if (alpha > 0.0f) {
                const auto* uv = b.material->GetParam("u_UVScale");
                const auto* color = b.material->GetParam("u_BaseColor");
                shader->Set("u_UVScale", uv ? std::get<glm::vec2>(*uv) : glm::vec2(1.0f));
                shader->Set("u_BaseColor", color ? std::get<glm::vec4>(*color) : glm::vec4(1.0f));
                Assets::Get(b.material->GetTexture("u_AlbedoMap"))->Bind(0);
                shader->Set("u_AlbedoMap", 0);
            }
        }
        b.mesh->DrawInstanced(b.count, b.first);
        ++g_stats.drawCalls;
        g_stats.shadowCasters += b.count;
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    SetFaceCulling(true);
}

void MainPass() {
    EMBER_PROFILE_SCOPE("Main pass");
    glBindFramebuffer(GL_FRAMEBUFFER, g_hdrFbo);
    glViewport(0, 0, g_width, g_height);
    if (g_wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);

    const Material* bound = nullptr;
    Shader* shader = nullptr;
    for (const Batch& b : g_batches) {
        if (b.visibleCount == 0) continue;
        if (b.material != bound) {
            shader = b.material->Bind();
            bound = b.material;
            ++g_stats.materialBinds;
            SetFaceCulling(!b.material->state.doubleSided);
            if (shader) {
                BindBoneBlock(*shader);
                UploadScene(*shader);
            }
        }
        if (!shader) continue;
        SetSkin(*shader, b.skin);
        if (b.skin >= 0) ++g_stats.skinned;
        b.mesh->DrawInstanced(b.visibleCount, b.visibleFirst);
        ++g_stats.drawCalls;
        g_stats.instances += b.visibleCount;
        g_stats.triangles += b.visibleCount * (b.mesh->IndexCount() / 3);
    }
    SetFaceCulling(true);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
}

void SkyPass() {
    Shader* s = Assets::Get(g_skyShader);
    if (!s) return;
    glDepthFunc(GL_LEQUAL); // the triangle sits exactly on the far plane
    glDepthMask(GL_FALSE);
    s->Bind();
    s->Set("u_InvViewProjection", glm::inverse(g_scene.projection * g_scene.view));
    s->Set("u_SkyZenith", g_scene.skyZenith);
    s->Set("u_SkyHorizon", g_scene.skyHorizon);
    s->Set("u_GroundColor", g_scene.groundColor);
    s->Set("u_AmbientIntensity", g_scene.ambientIntensity);
    s->Set("u_LightDir", glm::normalize(g_scene.lightDirection));
    s->Set("u_LightColor", g_scene.lightColor);
    s->Set("u_SunSize", g_scene.sunSize);
    glBindVertexArray(g_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ++g_stats.drawCalls;
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
}

void ParticlePass() {
    Shader* s = Assets::Get(g_particleShader);
    if (!s || g_particleBatches.empty()) return;
    EMBER_PROFILE_SCOPE("Particles pass");
    // Far emitters first so nearer smoke covers farther smoke.
    std::sort(g_particleBatches.begin(), g_particleBatches.end(),
              [](const ParticleBatch& a, const ParticleBatch& b) { return a.distance > b.distance; });

    glBindBuffer(GL_ARRAY_BUFFER, g_particleVbo);
    if (g_particles.size() > g_particleCapacity) g_particleCapacity = std::max<std::size_t>(g_particles.size() * 2, 4096);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(g_particleCapacity * sizeof(ParticleInstance)), nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(g_particles.size() * sizeof(ParticleInstance)), g_particles.data());

    glBindFramebuffer(GL_FRAMEBUFFER, g_hdrFbo);
    glViewport(0, 0, g_width, g_height);
    glDepthMask(GL_FALSE); // test against the scene, but don't hide each other
    glEnable(GL_BLEND);
    SetFaceCulling(false);
    s->Bind();
    s->Set("u_View", g_scene.view);
    s->Set("u_Projection", g_scene.projection);
    glBindVertexArray(g_particleVao);
    for (const ParticleBatch& b : g_particleBatches) {
        if (b.additive) glBlendFunc(GL_ONE, GL_ONE);
        else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        s->Set("u_Additive", b.additive ? 1 : 0);
        const std::size_t base = b.first * sizeof(ParticleInstance);
        for (int i = 0; i < 4; ++i)
            glVertexAttribPointer(GLuint(i), 4, GL_FLOAT, GL_FALSE, sizeof(ParticleInstance),
                                  reinterpret_cast<void*>(base + sizeof(glm::vec4) * std::size_t(i)));
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, GLsizei(b.count));
        ++g_stats.drawCalls;
        g_stats.particles += unsigned(b.count);
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    SetFaceCulling(true);
}

void TonemapPass() {
    Shader* s = Assets::Get(g_tonemapShader);
    glBindFramebuffer(GL_FRAMEBUFFER, g_capture ? g_capFbo : (g_outputToTexture ? g_outFbo : 0));
    glViewport(0, 0, g_width, g_height);
    if (!s) return;
    glDisable(GL_DEPTH_TEST);
    s->Bind();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_hdrColor);
    s->Set("u_HDR", 0);
    s->Set("u_Exposure", g_scene.exposure);
    glBindVertexArray(g_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ++g_stats.drawCalls;
    glEnable(GL_DEPTH_TEST);
}

} // namespace

// --- public API ------------------------------------------------------------------------------
void Renderer::Init(int width, int height) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_FRAMEBUFFER_SRGB); // the tonemap pass does the linear -> sRGB conversion itself
    glGenBuffers(1, &g_instanceVbo);
    glGenVertexArrays(1, &g_emptyVao);

    g_shadowShader = Assets::LoadShader("engine/shaders/shadow.vert", "engine/shaders/shadow.frag");
    g_skyShader = Assets::LoadShader("engine/shaders/fullscreen.vert", "engine/shaders/sky.frag");
    g_tonemapShader = Assets::LoadShader("engine/shaders/fullscreen.vert", "engine/shaders/tonemap.frag");
    g_particleShader = Assets::LoadShader("engine/shaders/particle.vert", "engine/shaders/particle.frag");

    glGenBuffers(1, &g_boneUbo);
    GLint align = 256;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
    if (align > 0 && kBoneSlotBytes % align != 0) EMBER_WARN("Uniform buffer alignment {} does not divide 8 KB", align);

    // Particle VAO: four vec4 attributes, one set per instance (the quad corners come from gl_VertexID).
    glGenVertexArrays(1, &g_particleVao);
    glGenBuffers(1, &g_particleVbo);
    glBindVertexArray(g_particleVao);
    glBindBuffer(GL_ARRAY_BUFFER, g_particleVbo);
    for (int i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(GLuint(i));
        glVertexAttribPointer(GLuint(i), 4, GL_FLOAT, GL_FALSE, sizeof(ParticleInstance),
                              reinterpret_cast<void*>(sizeof(glm::vec4) * std::size_t(i)));
        glVertexAttribDivisor(GLuint(i), 1);
    }
    glBindVertexArray(0);

    CreateShadowTarget();
    Resize(width, height);
}

void Renderer::Resize(int width, int height) {
    width = std::max(width, 1);
    height = std::max(height, 1);
    if (width == g_width && height == g_height && g_hdrFbo) return;
    g_width = width;
    g_height = height;
    CreateHdrTarget();
    CreateOutputTarget();
}

void Renderer::SetOutputToTexture(bool enabled) {
    if (enabled == g_outputToTexture) return;
    g_outputToTexture = enabled;
    CreateOutputTarget();
}
bool Renderer::OutputsToTexture() { return g_outputToTexture; }
void Renderer::SetCapture(bool enabled) {
    g_capture = enabled;
    if (!enabled || (g_capFbo && g_capW == g_width && g_capH == g_height)) return;
    if (g_capFbo) glDeleteFramebuffers(1, &g_capFbo), glDeleteTextures(1, &g_capColor);
    g_capW = g_width, g_capH = g_height;
    glGenTextures(1, &g_capColor);
    glBindTexture(GL_TEXTURE_2D, g_capColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_width, g_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &g_capFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_capFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_capColor, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) EMBER_ERROR("Capture framebuffer incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
unsigned Renderer::CaptureTexture() { return g_capColor; }
unsigned Renderer::OutputTexture() { return g_outColor; }
glm::ivec2 Renderer::OutputSize() { return {g_width, g_height}; }

void Renderer::SetShadowMapSize(int size) {
    g_shadowSize = std::clamp(size, 256, 8192);
    CreateShadowTarget();
}

void Renderer::Shutdown() {
    glDeleteBuffers(1, &g_instanceVbo);
    glDeleteVertexArrays(1, &g_emptyVao);
    glDeleteFramebuffers(1, &g_hdrFbo);
    glDeleteTextures(1, &g_hdrColor);
    glDeleteRenderbuffers(1, &g_hdrDepth);
    glDeleteFramebuffers(1, &g_shadowFbo);
    glDeleteTextures(1, &g_shadowTex);
    glDeleteFramebuffers(1, &g_outFbo);
    glDeleteTextures(1, &g_outColor);
    if (g_capFbo) glDeleteFramebuffers(1, &g_capFbo), glDeleteTextures(1, &g_capColor);
    glDeleteBuffers(1, &g_boneUbo);
    glDeleteBuffers(1, &g_particleVbo);
    glDeleteVertexArrays(1, &g_particleVao);
    g_boneUbo = g_particleVbo = g_particleVao = 0;
    g_boneUboCapacity = g_particleCapacity = 0;
    g_outFbo = g_outColor = 0;
    g_instanceVbo = g_emptyVao = g_hdrFbo = g_hdrColor = g_hdrDepth = g_shadowFbo = g_shadowTex = 0;
    g_instanceCapacity = 0;
}

void Renderer::BindInstanceAttributes(std::uint32_t firstInstance) {
    if (!g_instanceVbo) return;
    glBindBuffer(GL_ARRAY_BUFFER, g_instanceVbo);
    const auto base = std::size_t(firstInstance) * sizeof(InstanceData);
    for (int i = 0; i < 4; ++i) { // mat4 model -> locations 4..7
        glEnableVertexAttribArray(GLuint(4 + i));
        glVertexAttribPointer(GLuint(4 + i), 4, GL_FLOAT, GL_FALSE, sizeof(InstanceData),
                              reinterpret_cast<void*>(base + sizeof(glm::vec4) * std::size_t(i)));
        glVertexAttribDivisor(GLuint(4 + i), 1);
    }
    for (int i = 0; i < 3; ++i) { // mat3 normal -> locations 8..10
        glEnableVertexAttribArray(GLuint(8 + i));
        glVertexAttribPointer(GLuint(8 + i), 3, GL_FLOAT, GL_FALSE, sizeof(InstanceData),
                              reinterpret_cast<void*>(base + offsetof(InstanceData, normal0) +
                                                      sizeof(glm::vec4) * std::size_t(i)));
        glVertexAttribDivisor(GLuint(8 + i), 1);
    }
}

void Renderer::BeginFrame() {
    g_stats = {};
    g_queue.clear();
    g_instances.clear();
    g_bones.clear();
    g_particles.clear();
    g_particleBatches.clear();
    glBindFramebuffer(GL_FRAMEBUFFER, g_hdrFbo);
    glViewport(0, 0, g_width, g_height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void Renderer::SetScene(const SceneData& scene) {
    g_scene = scene;
    ExtractFrustum(scene.projection * scene.view);
}

void Renderer::Submit(const Mesh& mesh, const Material& material, const glm::mat4& world) {
    ++g_stats.submitted;
    const glm::vec3 center = glm::vec3(world * glm::vec4(mesh.BoundsCenter(), 1.0f));
    const float scale = std::max({glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])),
                                  glm::length(glm::vec3(world[2]))});
    const glm::vec4 sphere(center, mesh.BoundsRadius() * scale);
    const bool visible = !g_cullingEnabled || SphereVisible(sphere);
    if (!visible) ++g_stats.culled;

    const glm::mat3 n = glm::inverseTranspose(glm::mat3(world));
    g_queue.push_back({&material, &mesh, -1, material.state.alphaTested, visible, std::uint32_t(g_instances.size()), sphere});
    g_instances.push_back({world, glm::vec4(n[0], 0.0f), glm::vec4(n[1], 0.0f), glm::vec4(n[2], 0.0f)});
}

void Renderer::SubmitSkinned(const Mesh& mesh, const Material& material, const glm::mat4& world, const glm::mat4* bones,
                             int boneCount, const glm::vec4& bounds) {
    ++g_stats.submitted;
    const bool visible = !g_cullingEnabled || SphereVisible(bounds);
    if (!visible) ++g_stats.culled;
    const int slot = int(g_bones.size() / kBonesPerSlot);
    g_bones.resize(g_bones.size() + kBonesPerSlot, glm::mat4(1.0f));
    std::copy_n(bones, std::min(boneCount, kBonesPerSlot), g_bones.begin() + std::ptrdiff_t(slot) * kBonesPerSlot);
    const glm::mat3 n = glm::inverseTranspose(glm::mat3(world));
    g_queue.push_back({&material, &mesh, slot, material.state.alphaTested, visible, std::uint32_t(g_instances.size()), bounds});
    g_instances.push_back({world, glm::vec4(n[0], 0.0f), glm::vec4(n[1], 0.0f), glm::vec4(n[2], 0.0f)});
}

void Renderer::SubmitParticles(const ParticleInstance* particles, std::size_t count, bool additive, float distance) {
    if (!count) return;
    g_particleBatches.push_back({g_particles.size(), count, additive, distance});
    g_particles.insert(g_particles.end(), particles, particles + count);
}

void Renderer::EndFrame() {
    {
        EMBER_PROFILE_SCOPE("Sort+Upload");
        BuildBatches();
        if (!g_queue.empty()) UploadInstances();
        UploadBones();
    }
    g_shadowsThisFrame = g_scene.shadows && glm::dot(g_scene.lightColor, g_scene.lightColor) > 0.0f && !g_queue.empty();
    if (g_shadowsThisFrame) {
        ComputeLightMatrix();
        ShadowPass();
    }
    MainPass();
    SkyPass();
    ParticlePass();
    TonemapPass();
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    g_lastStats = g_stats;
#ifndef NDEBUG
    for (GLenum err; (err = glGetError()) != GL_NO_ERROR;) EMBER_ERROR("OpenGL error 0x{:04X}", err);
#endif
}

void Renderer::SetWireframe(bool enabled) { g_wireframe = enabled; }
void Renderer::SetCulling(bool enabled) { g_cullingEnabled = enabled; }
const RenderStats& Renderer::Stats() { return g_lastStats; }

bool Renderer::SaveScreenshot(const std::filesystem::path& file, int width, int height) {
    std::vector<unsigned char> pixels(std::size_t(width) * height * 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());

    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    out << "P6\n" << width << ' ' << height << "\n255\n";
    for (int y = height - 1; y >= 0; --y) // OpenGL rows start at the bottom
        out.write(reinterpret_cast<const char*>(&pixels[std::size_t(y) * width * 3]), std::streamsize(width) * 3);
    EMBER_INFO("Saved screenshot {}", file.string());
    return true;
}

} // namespace ember
