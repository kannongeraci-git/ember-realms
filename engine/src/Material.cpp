#include "ember/Material.h"
#include "ember/Assets.h"
#include "ember/Log.h"
#include "ember/Shader.h"
#include "ember/Texture.h"

#include <algorithm>

namespace ember {

Material::Material(Handle<Shader> shader, std::string name) : m_shader(shader), m_name(std::move(name)) {}

Handle<Shader> Material::LitShader() {
    return Assets::LoadShader("engine/shaders/lit.vert", "engine/shaders/lit.frag"); // cached after first call
}

MaterialRef Material::CreateLit(std::string name) {
    auto m = std::make_shared<Material>(LitShader(), std::move(name));
    m->SetTexture("u_AlbedoMap", Assets::WhiteTexture());
    m->SetTexture("u_EmissiveMap", Assets::WhiteTexture());
    m->SetTexture("u_MetallicRoughnessMap", Assets::WhiteTexture()); // multiplies the factors below
    m->SetTexture("u_NormalMap", Assets::FlatNormalTexture());
    m->SetTexture("u_OcclusionMap", Assets::WhiteTexture());
    m->Set("u_NormalScale", 1.0f);
    m->Set("u_OcclusionStrength", 1.0f);
    m->Set("u_BaseColor", glm::vec4(1.0f));
    m->Set("u_Emissive", glm::vec3(0.0f));
    m->Set("u_Metallic", 0.0f);
    m->Set("u_Roughness", 0.6f);
    m->Set("u_AlphaCutoff", 0.0f);
    m->Set("u_RimColor", glm::vec3(0.0f));
    m->Set("u_UVScale", glm::vec2(1.0f));
    return m;
}

void Material::Set(const std::string& uniform, Value value) {
    auto it = std::find_if(m_params.begin(), m_params.end(), [&](const Param& p) { return p.name == uniform; });
    if (it != m_params.end()) it->value = value;
    else m_params.push_back({uniform, value});
}

void Material::SetTexture(const std::string& sampler, Handle<Texture> texture) {
    auto it = std::find_if(m_textures.begin(), m_textures.end(),
                           [&](const TextureSlot& t) { return t.sampler == sampler; });
    if (it != m_textures.end()) it->texture = texture;
    else m_textures.push_back({sampler, texture});
}

const Material::Value* Material::GetParam(const std::string& uniform) const {
    for (const Param& p : m_params)
        if (p.name == uniform) return &p.value;
    return nullptr;
}

Handle<Texture> Material::GetTexture(const std::string& sampler) const {
    for (const TextureSlot& t : m_textures)
        if (t.sampler == sampler) return t.texture;
    return {};
}

Shader* Material::Bind() const {
    Shader* shader = Assets::Get(m_shader);
    if (!shader) return nullptr;
    shader->Bind();

    for (const Param& p : m_params)
        std::visit([&](const auto& v) { shader->Set(p.name, v); }, p.value);

    for (unsigned slot = 0; slot < m_textures.size(); ++slot) {
        Assets::Get(m_textures[slot].texture)->Bind(slot); // Get() falls back to the 'missing' texture
        shader->Set(m_textures[slot].sampler, int(slot));
    }
    return shader;
}

} // namespace ember
