#pragma once

#include "ember/Window.h"

#include <memory>

union SDL_Event;
#include <string>

namespace ember {

struct ApplicationDesc {
    WindowDesc window;
    double fixedTimestep = 1.0 / 60.0; // physics / gameplay tick (seconds)
    int maxFixedStepsPerFrame = 5;     // prevents the "spiral of death" after a hitch

    // Automation (also settable from the command line):
    //   --frames N            quit after N rendered frames
    //   --screenshot out.ppm  save the last frame before quitting
    //   --hidden              do not show the window
    int quitAfterFrames = 0;
    bool fixedFrameTime = false; // every frame advances exactly one fixed step (deterministic tests)
    bool skipRendering = false;  // simulate only: no drawing at all (fast automated tests)
    std::string screenshotPath;
};

// Owns the main loop. Derive from it and override the hooks:
//
//   OnInit()            once, after the window + GL context exist
//   OnFixedUpdate(dt)   0..N times per frame at a fixed rate (physics, gameplay)
//   OnUpdate(dt)        once per frame with the real frame time (camera, UI)
//   OnRender(alpha)     once per frame; alpha = how far we are between fixed ticks
//   OnShutdown()        once, before the GL context is destroyed
class Application {
public:
    Application(ApplicationDesc desc, int argc = 0, char** argv = nullptr);
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int Run();
    void Quit() { m_running = false; }

    Window& GetWindow() { return *m_window; }
    double Time() const { return m_time; }        // seconds since start
    double FrameTime() const { return m_frameDt; } // last frame duration
    double Fps() const { return m_fps; }

    // When false, window resizes don't resize the renderer (the editor sizes it to its viewport).
    void SetRendererFollowsWindow(bool follow) { m_rendererFollowsWindow = follow; }
    void SetQuitOnEscape(bool quit) { m_quitOnEscape = quit; }

protected:
    virtual void OnInit() {}
    virtual void OnFixedUpdate(float /*dt*/) {}
    virtual void OnUpdate(float /*dt*/) {}
    virtual void OnRender(float /*alpha*/) {}
    virtual void OnShutdown() {}
    virtual void OnResize(int /*width*/, int /*height*/) {}
    // Every raw SDL event, before the engine's Input sees it (editor UI hooks in here).
    virtual void OnEvent(const SDL_Event& /*event*/) {}
    // After the 3D frame is finished, before it is shown (editor UI draws here).
    virtual void OnPostRender() {}


private:
    void PumpEvents();
    void ParseArgs(int argc, char** argv);

    ApplicationDesc m_desc;
    std::unique_ptr<Window> m_window;
    bool m_running = false;
    double m_time = 0.0;
    double m_frameDt = 0.0;
    double m_fps = 0.0;
    bool m_rendererFollowsWindow = true;
    bool m_quitOnEscape = true;
};

} // namespace ember
