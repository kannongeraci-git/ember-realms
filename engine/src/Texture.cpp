#include "ember/Texture.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"

#include <glad/gl.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>

namespace ember {

namespace {

GLint ToGL(TextureWrap wrap) {
    switch (wrap) {
        case TextureWrap::Repeat: return GL_REPEAT;
        case TextureWrap::ClampToEdge: return GL_CLAMP_TO_EDGE;
        case TextureWrap::MirroredRepeat: return GL_MIRRORED_REPEAT;
    }
    return GL_REPEAT;
}

float MaxAnisotropy() {
    static const float value = [] {
        float v = 1.0f;
        if (GLAD_GL_EXT_texture_filter_anisotropic || GLAD_GL_ARB_texture_filter_anisotropic)
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &v);
        return v;
    }();
    return value;
}

} // namespace

std::unique_ptr<Texture> Texture::FromFile(std::string_view assetPath, const TextureDesc& desc) {
    auto bytes = fs::ReadBytes(assetPath);
    if (!bytes) return nullptr;
    return FromEncoded(*bytes, desc, std::string(assetPath));
}

std::unique_ptr<Texture> Texture::FromEncoded(std::span<const std::uint8_t> encoded, const TextureDesc& desc,
                                              std::string debugName) {
    stbi_set_flip_vertically_on_load_thread(desc.flipVertically ? 1 : 0);
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(encoded.data(), int(encoded.size()), &w, &h, &channels, 4);
    if (!pixels) {
        EMBER_ERROR("Could not decode image '{}': {}", debugName, stbi_failure_reason());
        return nullptr;
    }
    // FromRGBA expects top-to-bottom rows; stb already flipped if requested, so don't flip again.
    TextureDesc uploadDesc = desc;
    uploadDesc.flipVertically = false;
    auto texture = FromRGBA(w, h, pixels, uploadDesc, std::move(debugName));
    stbi_image_free(pixels);
    if (texture) texture->m_desc = desc; // remember the caller's settings (incl. the flip)
    if (texture) EMBER_TRACE("Texture '{}' {}x{} ({} channels in file)", texture->m_name, w, h, channels);
    return texture;
}

bool Texture::Decode(std::span<const std::uint8_t> encoded, int& width, int& height, std::vector<std::uint8_t>& rgba) {
    stbi_set_flip_vertically_on_load_thread(0);
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(encoded.data(), int(encoded.size()), &width, &height, &channels, 4);
    if (!pixels) return false;
    rgba.assign(pixels, pixels + std::size_t(width) * std::size_t(height) * 4);
    stbi_image_free(pixels);
    return true;
}

std::unique_ptr<Texture> Texture::FromRGBA(int width, int height, const std::uint8_t* rgba, const TextureDesc& desc,
                                           std::string debugName) {
    std::unique_ptr<Texture> t(new Texture());
    t->m_width = width;
    t->m_height = height;
    t->m_name = std::move(debugName);
    t->m_desc = desc;

    glGenTextures(1, &t->m_id);
    glBindTexture(GL_TEXTURE_2D, t->m_id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, desc.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, width, height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, rgba);

    const bool mips = desc.generateMips && desc.filter == TextureFilter::Trilinear;
    if (mips) glGenerateMipmap(GL_TEXTURE_2D);

    GLint minFilter = GL_LINEAR, magFilter = GL_LINEAR;
    if (desc.filter == TextureFilter::Nearest) minFilter = magFilter = GL_NEAREST;
    if (mips) minFilter = GL_LINEAR_MIPMAP_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, ToGL(desc.wrap));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, ToGL(desc.wrap));

    if (desc.anisotropy > 1.0f && MaxAnisotropy() > 1.0f)
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(desc.anisotropy, MaxAnisotropy()));

    glBindTexture(GL_TEXTURE_2D, 0);
    return t;
}

std::unique_ptr<Texture> Texture::SolidColor(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    const std::uint8_t px[4] = {r, g, b, a};
    TextureDesc desc;
    desc.generateMips = false;
    desc.filter = TextureFilter::Nearest;
    return FromRGBA(1, 1, px, desc, "solid");
}

Texture::~Texture() {
    if (m_id) glDeleteTextures(1, &m_id);
}

void Texture::Bind(unsigned slot) const {
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(GL_TEXTURE_2D, m_id);
}

} // namespace ember
