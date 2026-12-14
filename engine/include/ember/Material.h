#pragma once
// A Material = a shader + the textures, parameters and render state to draw a surface.
// Many meshes share one Material (100 crates, one material, one texture upload).
//
//   auto crate = Material::CreateLit("Crate");          // engine lit shader + safe defaults
//   crate->SetTexture("u_AlbedoMap", Assets::LoadTexture("assets/textures/crate.png"));
//   crate->Set("u_Roughness", 0.7f);
//
// Important: uniforms live in the *shader program*, which materials share. A material
// must therefore set every uniform the shader reads, or it inherits the previous
// material's value. CreateLit() sets all of them to defaults for you.

#include "ember/Handle.h"

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace ember {

class Shader;
class Texture;
class Material;

using MaterialRef = std::shared_ptr<Material>;

struct RenderState {
    bool doubleSided = false; // disables back-face culling
    bool alphaTested = false; // uses discard (sorted after opaque so early-Z helps)
};

class Material {
public:
    using Value = std::variant<int, float, glm::vec2, glm::vec3, glm::vec4>;

    Material(Handle<Shader> shader, std::string name = "material");

    // Material for the engine's built-in PBR shader (engine/shaders/lit.*), with every
    // parameter set to a sensible default: white, rough, non-metallic, opaque, flat normals.
    //
    // Textures: u_AlbedoMap (sRGB), u_MetallicRoughnessMap (G = roughness, B = metallic),
    //           u_NormalMap (tangent space), u_OcclusionMap (R), u_EmissiveMap (sRGB).
    // Params:   u_BaseColor (vec4), u_Metallic, u_Roughness, u_Emissive (vec3), u_NormalScale,
    //           u_OcclusionStrength, u_AlphaCutoff (> 0 = alpha test), u_UVScale (vec2).
    static MaterialRef CreateLit(std::string name = "lit");
    static Handle<Shader> LitShader();

    void Set(const std::string& uniform, Value value);
    void SetTexture(const std::string& sampler, Handle<Texture> texture);

    // Read back a parameter or texture (nullptr / invalid handle when not set).
    const Value* GetParam(const std::string& uniform) const;
    Handle<Texture> GetTexture(const std::string& sampler) const;

    // Binds the shader, uploads parameters, binds textures to consecutive slots.
    // Returns the bound shader (nullptr if the shader is gone).
    Shader* Bind() const;

    RenderState state;

    struct Param {
        std::string name;
        Value value;
    };
    struct TextureSlot {
        std::string sampler;
        Handle<Texture> texture;
    };
    const std::vector<Param>& Params() const { return m_params; }
    const std::vector<TextureSlot>& Textures() const { return m_textures; }

    Handle<Shader> GetShader() const { return m_shader; }
    void SetShader(Handle<Shader> shader) { m_shader = shader; }
    const std::string& Name() const { return m_name; }

private:
    Handle<Shader> m_shader;
    std::string m_name;
    std::vector<Param> m_params;
    std::vector<TextureSlot> m_textures;
};

} // namespace ember
