#pragma once
// Asset manager: loads each file once, hands out handles, caches by path.
//
//   auto crate = Assets::LoadTexture("assets/textures/crate.png");  // loads from disk/embedded
//   auto again = Assets::LoadTexture("assets/textures/crate.png");  // cache hit, same handle
//   Texture* t = Assets::Get(crate);

#include "ember/Handle.h"
#include "ember/Model.h"
#include "ember/Shader.h"
#include "ember/Texture.h"

#include <memory>
#include <string>
#include <string_view>

namespace ember {

struct AssetStats {
    std::size_t texturesLoaded = 0;
    std::size_t shadersLoaded = 0;
    std::size_t modelsLoaded = 0;
    std::size_t cacheHits = 0;
    std::size_t loadFailures = 0;
};

class Assets {
public:
    static Handle<Texture> LoadTexture(std::string_view path, const TextureDesc& desc = {});
    static Handle<Shader> LoadShader(std::string_view vertexPath, std::string_view fragmentPath);

    // A texture by its saved name: a file path, or "builtin:white" / "builtin:flat-normal" / "builtin:missing".
    static Handle<Texture> LoadTextureSource(std::string_view source, bool srgb = true);

    // A built-in mesh by its source string, e.g. "builtin:cube:1" or "builtin:sphere:0.5:32:16". Cached.
    static std::shared_ptr<Mesh> LoadMesh(std::string_view source);

    // glTF 2.0 (.gltf or .glb). Cached by path; nullptr on failure.
    static std::shared_ptr<Model> LoadModel(std::string_view path);

    // Register something created in code (procedural texture, inline shader) under a name.
    static Handle<Texture> AddTexture(std::string name, std::unique_ptr<Texture> texture);

    static Texture* Get(Handle<Texture> h);
    static Shader* Get(Handle<Shader> h);

    // Built-in fallbacks so a missing file never crashes the game.
    static Handle<Texture> WhiteTexture();
    static Handle<Texture> MissingTexture(); // magenta/black checker
    static Handle<Texture> FlatNormalTexture(); // (0.5, 0.5, 1): "no bump" for normal maps

    // Recompiles every shader from its files (bound to F5 in the sandbox).
    static void ReloadShaders();

    static const AssetStats& Stats();
    static void Shutdown(); // frees all GPU resources; call before the GL context dies
};

} // namespace ember
