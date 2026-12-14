#pragma once

#include <string>
#include <string_view>

struct SDL_Window;

namespace ember {

struct WindowDesc {
    std::string title = "Ember";
    int width = 1280;
    int height = 720;
    bool vsync = true;
    bool resizable = true;
    bool hidden = false; // for automated tests
};

// Owns the OS window and the OpenGL 4.1 core context.
class Window {
public:
    explicit Window(const WindowDesc& desc);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    void SwapBuffers();
    void SetVSync(bool enabled);
    void SetTitle(const std::string& title);
    void SetFullscreen(bool fullscreen); // borderless, at the desktop resolution
    bool SetIcon(std::string_view imageAssetPath); // a PNG (via the virtual file system) for the title bar / taskbar
    bool IsFullscreen() const;

    // Size in pixels of the drawable area (differs from window size on HiDPI).
    int Width() const { return m_width; }
    int Height() const { return m_height; }
    float AspectRatio() const { return m_height > 0 ? float(m_width) / float(m_height) : 1.0f; }

    void OnResize(); // called by Application when SDL reports a size change
    SDL_Window* Native() const { return m_window; }
    void* GLContext() const { return m_glContext; }

private:
    SDL_Window* m_window = nullptr;
    void* m_glContext = nullptr;
    int m_width = 0;
    int m_height = 0;
};

} // namespace ember
