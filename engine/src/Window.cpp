#include "ember/Window.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"

#include <stb_image.h>

#include <SDL.h>
#include <glad/gl.h>

#include <stdexcept>

namespace ember {

Window::Window(const WindowDesc& desc) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI;
    if (desc.resizable) flags |= SDL_WINDOW_RESIZABLE;
    flags |= desc.hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN;

    m_window = SDL_CreateWindow(desc.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                desc.width, desc.height, flags);
    if (!m_window) throw std::runtime_error(std::string("SDL_CreateWindow failed: ") + SDL_GetError());

    m_glContext = SDL_GL_CreateContext(m_window);
    if (!m_glContext) throw std::runtime_error(std::string("SDL_GL_CreateContext failed: ") + SDL_GetError());
    SDL_GL_MakeCurrent(m_window, m_glContext);

    const int glVersion = gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress));
    if (!glVersion) throw std::runtime_error("Failed to load OpenGL functions (glad)");

    EMBER_INFO("OpenGL {}.{} | {} | {}", GLAD_VERSION_MAJOR(glVersion), GLAD_VERSION_MINOR(glVersion),
               reinterpret_cast<const char*>(glGetString(GL_VENDOR)),
               reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

    SetVSync(desc.vsync);
    OnResize();
}

Window::~Window() {
    if (m_glContext) SDL_GL_DeleteContext(m_glContext);
    if (m_window) SDL_DestroyWindow(m_window);
}

void Window::SwapBuffers() { SDL_GL_SwapWindow(m_window); }

void Window::SetVSync(bool enabled) {
    // Prefer adaptive vsync (-1); fall back to regular vsync if unsupported.
    if (enabled && SDL_GL_SetSwapInterval(-1) == 0) return;
    SDL_GL_SetSwapInterval(enabled ? 1 : 0);
}

void Window::SetTitle(const std::string& title) { SDL_SetWindowTitle(m_window, title.c_str()); }

void Window::OnResize() {
    SDL_GL_GetDrawableSize(m_window, &m_width, &m_height);
    glViewport(0, 0, m_width, m_height);
}

void Window::SetFullscreen(bool fullscreen) {
    SDL_SetWindowFullscreen(m_window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    OnResize();
}

bool Window::IsFullscreen() const { return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0; }

bool Window::SetIcon(std::string_view imageAssetPath) {
    auto bytes = fs::ReadBytes(imageAssetPath);
    if (!bytes) return false;
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(bytes->data(), int(bytes->size()), &w, &h, &channels, 4);
    if (!pixels) return false;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
    if (surface) {
        SDL_SetWindowIcon(m_window, surface);
        SDL_FreeSurface(surface);
    }
    stbi_image_free(pixels);
    return surface != nullptr;
}

} // namespace ember
