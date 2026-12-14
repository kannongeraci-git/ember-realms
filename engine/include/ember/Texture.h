#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

enum class TextureFilter { Nearest, Linear, Trilinear };
enum class TextureWrap { Repeat, ClampToEdge, MirroredRepeat };

struct TextureDesc {
    bool srgb = true;          // true for colour (albedo) maps, false for data (normal, roughness) maps
    bool generateMips = true;
    bool flipVertically = true; // image files start top-left, OpenGL UVs start bottom-left
    TextureFilter filter = TextureFilter::Trilinear;
    TextureWrap wrap = TextureWrap::Repeat;
    float anisotropy = 8.0f;   // clamped to what the GPU supports; 1 = off
};

// An immutable 2D texture on the GPU.
class Texture {
public:
    // Decodes PNG/JPG/TGA/BMP/HDR (stb_image) from the virtual file system.
    static std::unique_ptr<Texture> FromFile(std::string_view assetPath, const TextureDesc& desc = {});
    static std::unique_ptr<Texture> FromEncoded(std::span<const std::uint8_t> encoded, const TextureDesc& desc = {},
                                                std::string debugName = "memory");
    // Raw RGBA8 pixels, rows top to bottom.
    static std::unique_ptr<Texture> FromRGBA(int width, int height, const std::uint8_t* rgba,
                                             const TextureDesc& desc = {}, std::string debugName = "pixels");
    // Decodes an encoded image to RGBA8 pixels (rows top to bottom) without making a texture. False on failure.
    static bool Decode(std::span<const std::uint8_t> encoded, int& width, int& height, std::vector<std::uint8_t>& rgba);
    static std::unique_ptr<Texture> SolidColor(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255);

    ~Texture();
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    void Bind(unsigned slot) const;

    int Width() const { return m_width; }
    int Height() const { return m_height; }
    unsigned Id() const { return m_id; }
    // For file textures the name is the asset path (scene files store it to reload the texture).
    const std::string& Name() const { return m_name; }
    void SetName(std::string name) { m_name = std::move(name); }
    const TextureDesc& Desc() const { return m_desc; }

private:
    Texture() = default;
    unsigned m_id = 0;
    int m_width = 0, m_height = 0;
    std::string m_name;
    TextureDesc m_desc;
};

} // namespace ember
