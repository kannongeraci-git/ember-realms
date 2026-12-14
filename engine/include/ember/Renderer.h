#pragma once
// Renderer: a queue that culls, sorts, instances and draws a frame in passes.
//
//   Renderer::BeginFrame();
//   Renderer::SetScene(sceneData);                  // camera, sun, sky, point lights
//   Renderer::Submit(mesh, material, worldMatrix);  // as many times as you like
//   Renderer::EndFrame();                           // runs the passes below
//
// Frame passes:
//   1. Shadow   - every shadow caster, depth only, from the sun, into a 4096^2 shadow map
//   2. Opaque   - visible objects into an HDR (16-bit float) buffer; PBR lighting + shadows
//   3. Sky       - procedural sky fills the pixels nothing else covered
//   4. Particles - camera-facing billboards, far to near, alpha or additive blending (no depth writes)
//   5. Tonemap   - exposure + ACES curve + sRGB, onto the screen
//
// Objects sharing a mesh and material are drawn with one instanced draw call per pass.
// Skinned meshes are drawn one at a time with their bone matrices in a uniform buffer.

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace ember {

class Mesh;
class Shader;
class Material;

struct RenderStats {
    unsigned submitted = 0;     // objects handed to Submit()
    unsigned culled = 0;        // outside the camera view (still cast shadows)
    unsigned instances = 0;     // objects drawn in the main pass
    unsigned drawCalls = 0;     // GPU draw calls, all passes
    unsigned shadowCasters = 0; // objects drawn into the shadow map
    unsigned triangles = 0;     // main pass
    unsigned materialBinds = 0;
    unsigned skinned = 0;   // skinned meshes drawn (main pass)
    unsigned particles = 0; // particles drawn
};

// One particle as the GPU sees it (see Particles.h for the simulation).
struct ParticleInstance {
    glm::vec4 positionSize;    // world position, radius
    glm::vec4 color;           // linear HDR rgb, alpha
    glm::vec4 velocityStretch; // world velocity, stretch along it (0 = round)
    glm::vec4 misc;            // rotation, shape (0 soft, 1 smoke, 2 spark), random seed, unused
};

struct PointLight {
    glm::vec3 position{0.0f};
    glm::vec3 color{1.0f}; // already multiplied by intensity
    float range = 10.0f;   // light fades to zero at this distance
};

// Everything the renderer needs to know about the frame besides the objects.
struct SceneData {
    // Camera
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec3 cameraPosition{0.0f};

    // Sun (directional light)
    glm::vec3 lightDirection{0.0f, -1.0f, 0.0f}; // direction the light travels
    glm::vec3 lightColor{0.0f};                  // colour * intensity; 0 = no sun

    // Sky (also the ambient light)
    glm::vec3 skyZenith{0.09f, 0.22f, 0.55f};
    glm::vec3 skyHorizon{0.40f, 0.50f, 0.64f};
    glm::vec3 groundColor{0.12f, 0.11f, 0.10f};
    float ambientIntensity = 1.0f;
    float sunSize = 0.9996f; // cosine of the sun disk's angular radius
    float fogDensity = 0.0f;

    std::vector<PointLight> pointLights; // first kMaxPointLights are used

    // Shadows + output
    bool shadows = true;
    float shadowDistance = 60.0f; // shadows cover this far from the camera
    float exposure = 1.0f;
};

class Renderer {
public:
    static constexpr int kMaxPointLights = 8;

    static void Init(int width, int height);
    static void Resize(int width, int height); // size of the rendered image (window, or editor viewport)

    // Editor support: draw the final image into a texture instead of the screen.
    static void SetOutputToTexture(bool enabled);
    static bool OutputsToTexture();
    static unsigned OutputTexture(); // OpenGL texture id (RGBA8), valid while OutputsToTexture()
    static glm::ivec2 OutputSize();
    // Draw the next frame (BeginFrame ... EndFrame) into an off-screen texture of the render's size instead,
    // to show it in the UI (a character portrait, say); then switch back for the main frame.
    static void SetCapture(bool enabled);
    static unsigned CaptureTexture(); // OpenGL texture id (RGBA8, bottom row first); 0 until something is captured
    static void Shutdown();

    static void BeginFrame();
    static void SetScene(const SceneData& scene);
    static void Submit(const Mesh& mesh, const Material& material, const glm::mat4& world);
    // Skinned mesh: `bones` are mesh-space skinning matrices (up to 128). `bounds` (centre, radius)
    // replaces the bind-pose bounds for culling, since an animated mesh moves outside them.
    static void SubmitSkinned(const Mesh& mesh, const Material& material, const glm::mat4& world,
                              const glm::mat4* bones, int boneCount, const glm::vec4& bounds);
    static void SubmitParticles(const ParticleInstance* particles, std::size_t count, bool additive, float distance);
    static void EndFrame();

    static void SetWireframe(bool enabled);
    static void SetCulling(bool frustumCullingEnabled);
    static void SetShadowMapSize(int size); // default 4096
    static const RenderStats& Stats();

    // Writes the last presented frame (the screen) to a binary PPM image.
    static bool SaveScreenshot(const std::filesystem::path& file, int width, int height);

    // Internal: points vertex attributes 4..10 of the bound VAO at the instance buffer.
    static void BindInstanceAttributes(std::uint32_t firstInstance = 0);
};

} // namespace ember
