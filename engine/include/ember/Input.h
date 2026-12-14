#pragma once

#include <SDL_scancode.h>
#include <glm/vec2.hpp>

#include <array>

union SDL_Event;

namespace ember {

enum class MouseButton { Left = 1, Middle = 2, Right = 3 };

// Polled input state. Application feeds it SDL events once per frame.
//   if (Input::IsKeyDown(SDL_SCANCODE_W)) ...
//   if (Input::WasKeyPressed(SDL_SCANCODE_ESCAPE)) ...   // true only on the first frame
class Input {
public:
    static bool IsKeyDown(SDL_Scancode key);
    static bool WasKeyPressed(SDL_Scancode key);
    static bool WasKeyReleased(SDL_Scancode key);

    static bool IsMouseDown(MouseButton button);
    static bool WasMousePressed(MouseButton button);
    static glm::vec2 MousePosition();
    static glm::vec2 MouseDelta();  // movement since last frame (works in relative mode)
    static float ScrollDelta();     // wheel ticks since last frame

    // Hides the cursor and reports unbounded relative motion (for FPS cameras).
    static void SetRelativeMouse(bool enabled);
    static bool IsRelativeMouse();

    // While blocked, queries report "nothing pressed / no movement" (the editor uses this so
    // typing in a text box doesn't also drive the game).
    static void SetBlocked(bool keyboard, bool mouse);
    static bool KeyboardBlocked() { return s_blockKeyboard; }
    static bool MouseBlocked() { return s_blockMouse; }

    // --- engine internals ---
    static void BeginFrame();
    static void ProcessEvent(const SDL_Event& event);

private:
    static std::array<bool, SDL_NUM_SCANCODES> s_keys;
    static std::array<bool, SDL_NUM_SCANCODES> s_prevKeys;
    static std::array<bool, 8> s_mouse;
    static std::array<bool, 8> s_prevMouse;
    static glm::vec2 s_mousePos;
    static glm::vec2 s_mouseDelta;
    static float s_scroll;
    static bool s_blockKeyboard;
    static bool s_blockMouse;
};

} // namespace ember
