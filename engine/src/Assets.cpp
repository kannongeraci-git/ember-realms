#include "ember/Assets.h"
#include "ember/Log.h"
#include "ember/Mesh.h"

#include <array>
#include <format>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace ember {

namespace {

struct ShaderSource {
    std::string vertex, fragment;
};

struct State {
    ResourcePool<Texture> textures;
    ResourcePool<Shader> shaders;
    std::unordered_map<std::string, Handle<Texture>> textureCache;
    std::unordered_map<std::string, Handle<Shader>> shaderCache;
    std::unordered_map<Handle<Shader>, ShaderSource> shaderSources;
    std::unordered_map<std::string, std::shared_ptr<Model>> models;
    std::unordered_map<std::string, std::shared_ptr<Mesh>> meshes;
    Handle<Texture> white, missing, flatNormal;
    AssetStats stats;
};

State& S() {
    static State state;
    return state;
}

// Cache key includes the settings, so the same file loaded as sRGB and as linear are distinct.
std::string TextureKey(std::string_view path, const TextureDesc& d) {
    return std::format("{}|{}{}{}{}{}", path, d.srgb, d.generateMips, d.flipVertically, int(d.filter), int(d.wrap));
}

} // namespace

Handle<Texture> Assets::LoadTexture(std::string_view path, const TextureDesc& desc) {
    State& s = S();
    const std::string key = TextureKey(path, desc);
    if (auto it = s.textureCache.find(key); it != s.textureCache.end() && s.textures.Get(it->second)) {
        ++s.stats.cacheHits;
        return it->second;
    }

    auto texture = Texture::FromFile(path, desc);
    if (!texture) {
        ++s.stats.loadFailures;
        EMBER_WARN("Using the 'missing' texture for {}", path);
        return MissingTexture();
    }
    auto handle = s.textures.Add(std::move(texture));
    s.textureCache[key] = handle;
    ++s.stats.texturesLoaded;
    EMBER_INFO("Loaded texture {}", path);
    return handle;
}

Handle<Texture> Assets::AddTexture(std::string name, std::unique_ptr<Texture> texture) {
    if (!texture) return MissingTexture();
    auto handle = S().textures.Add(std::move(texture));
    S().textureCache["code:" + name] = handle;
    return handle;
}

Handle<Shader> Assets::LoadShader(std::string_view vertexPath, std::string_view fragmentPath) {
    State& s = S();
    const std::string key = std::format("{}|{}", vertexPath, fragmentPath);
    if (auto it = s.shaderCache.find(key); it != s.shaderCache.end() && s.shaders.Get(it->second)) {
        ++s.stats.cacheHits;
        return it->second;
    }

    auto shader = Shader::FromFiles(vertexPath, fragmentPath);
    if (!shader) {
        ++s.stats.loadFailures;
        return {};
    }
    auto handle = s.shaders.Add(std::move(shader));
    s.shaderCache[key] = handle;
    s.shaderSources[handle] = {std::string(vertexPath), std::string(fragmentPath)};
    ++s.stats.shadersLoaded;
    return handle;
}

std::shared_ptr<Model> Assets::LoadModel(std::string_view path) {
    State& s = S();
    const std::string key(path);
    if (auto it = s.models.find(key); it != s.models.end()) {
        ++s.stats.cacheHits;
        return it->second;
    }
    auto model = Model::Load(path);
    if (!model) {
        ++s.stats.loadFailures;
        return nullptr;
    }
    s.models[key] = model;
    ++s.stats.modelsLoaded;
    return model;
}

Handle<Texture> Assets::LoadTextureSource(std::string_view source, bool srgb) {
    if (source == "builtin:white") return WhiteTexture();
    if (source == "builtin:flat-normal") return FlatNormalTexture();
    if (source == "builtin:missing") return MissingTexture();
    TextureDesc desc;
    desc.srgb = srgb;
    return LoadTexture(source, desc);
}

std::shared_ptr<Mesh> Assets::LoadMesh(std::string_view source) {
    State& s = S();
    const std::string key(source);
    if (auto it = s.meshes.find(key); it != s.meshes.end()) return it->second;

    // "builtin:<shape>:<arg>:<arg>..." as produced by Mesh::Source()
    std::vector<std::string> parts;
    std::stringstream ss(key);
    for (std::string part; std::getline(ss, part, ':');) parts.push_back(part);
    auto num = [&](std::size_t i, float fallback) { return i < parts.size() ? std::stof(parts[i]) : fallback; };
    std::unique_ptr<Mesh> mesh;
    try {
        if (parts.size() >= 2 && parts[0] == "builtin") {
            const std::string& shape = parts[1];
            if (shape == "cube") mesh = Mesh::Cube(num(2, 1.0f));
            else if (shape == "plane") mesh = Mesh::Plane(num(2, 10.0f), num(3, 10.0f));
            else if (shape == "sphere") mesh = Mesh::Sphere(num(2, 0.5f), int(num(3, 32)), int(num(4, 16)));
            else if (shape == "capsule") mesh = Mesh::Capsule(num(2, 0.35f), num(3, 0.55f), int(num(4, 24)), int(num(5, 8)));
        }
    } catch (const std::exception&) {
        mesh = nullptr;
    }
    if (!mesh) {
        EMBER_WARN("Unknown mesh source '{}'", source);
        return nullptr;
    }
    auto shared = std::shared_ptr<Mesh>(std::move(mesh));
    s.meshes[key] = shared;
    return shared;
}

Texture* Assets::Get(Handle<Texture> h) {
    if (Texture* t = S().textures.Get(h)) return t;
    return S().textures.Get(MissingTexture());
}

Shader* Assets::Get(Handle<Shader> h) { return S().shaders.Get(h); }

Handle<Texture> Assets::WhiteTexture() {
    State& s = S();
    if (!s.textures.Get(s.white)) {
        auto t = Texture::SolidColor(255, 255, 255);
        t->SetName("builtin:white");
        s.white = s.textures.Add(std::move(t));
    }
    return s.white;
}

Handle<Texture> Assets::FlatNormalTexture() {
    State& s = S();
    if (!s.textures.Get(s.flatNormal)) {
        const std::uint8_t px[4] = {128, 128, 255, 255};
        TextureDesc desc;
        desc.srgb = false;
        desc.generateMips = false;
        desc.filter = TextureFilter::Nearest;
        s.flatNormal = s.textures.Add(Texture::FromRGBA(1, 1, px, desc, "builtin:flat-normal"));
    }
    return s.flatNormal;
}

Handle<Texture> Assets::MissingTexture() {
    State& s = S();
    if (!s.textures.Get(s.missing)) {
        std::array<std::uint8_t, 8 * 8 * 4> px{};
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const bool on = ((x / 2) + (y / 2)) % 2 == 0;
                std::uint8_t* p = &px[std::size_t(y * 8 + x) * 4];
                p[0] = on ? 255 : 0;
                p[1] = 0;
                p[2] = on ? 255 : 0;
                p[3] = 255;
            }
        TextureDesc desc;
        desc.filter = TextureFilter::Nearest;
        desc.generateMips = false;
        s.missing = s.textures.Add(Texture::FromRGBA(8, 8, px.data(), desc, "builtin:missing"));
    }
    return s.missing;
}

void Assets::ReloadShaders() {
    State& s = S();
    int ok = 0, failed = 0;
    for (auto& [handle, src] : s.shaderSources) {
        auto fresh = Shader::FromFiles(src.vertex, src.fragment);
        Shader* existing = s.shaders.Get(handle);
        if (fresh && existing) {
            *existing = std::move(*fresh); // same handle, new program: materials keep working
            ++ok;
        } else {
            ++failed; // keep the old program so the game keeps running
        }
    }
    EMBER_INFO("Reloaded shaders: {} ok, {} failed (old version kept)", ok, failed);
}

const AssetStats& Assets::Stats() { return S().stats; }

void Assets::Shutdown() {
    State& s = S();
    s.models.clear(); // meshes are freed here unless a scene still holds them
    s.meshes.clear();
    s.textures.Clear();
    s.shaders.Clear();
    s.textureCache.clear();
    s.shaderCache.clear();
    s.shaderSources.clear();
    s.white = {};
    s.missing = {};
    s.flatNormal = {};
}

} // namespace ember
