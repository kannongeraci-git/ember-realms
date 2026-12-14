#include "ember/Input.h"

#include <SDL.h>

namespace ember {

std::array<bool, SDL_NUM_SCANCODES> Input::s_keys{};
std::array<bool, SDL_NUM_SCANCODES> Input::s_prevKeys{};
std::array<bool, 8> Input::s_mouse{};
std::array<bool, 8> Input::s_prevMouse{};
glm::vec2 Input::s_mousePos{0.0f};
glm::vec2 Input::s_mouseDelta{0.0f};
float Input::s_scroll = 0.0f;
bool Input::s_blockKeyboard = false;
bool Input::s_blockMouse = false;

void Input::SetBlocked(bool keyboard, bool mouse) {
    s_blockKeyboard = keyboard;
    s_blockMouse = mouse;
}

bool Input::IsKeyDown(SDL_Scancode key) { return !s_blockKeyboard && s_keys[key]; }
bool Input::WasKeyPressed(SDL_Scancode key) { return !s_blockKeyboard && s_keys[key] && !s_prevKeys[key]; }
bool Input::WasKeyReleased(SDL_Scancode key) { return !s_blockKeyboard && !s_keys[key] && s_prevKeys[key]; }

bool Input::IsMouseDown(MouseButton b) { return !s_blockMouse && s_mouse[static_cast<int>(b)]; }
bool Input::WasMousePressed(MouseButton b) {
    const int i = static_cast<int>(b);
    return !s_blockMouse && s_mouse[i] && !s_prevMouse[i];
}
glm::vec2 Input::MousePosition() { return s_mousePos; }
glm::vec2 Input::MouseDelta() { return s_blockMouse ? glm::vec2(0.0f) : s_mouseDelta; }
float Input::ScrollDelta() { return s_blockMouse ? 0.0f : s_scroll; }

void Input::SetRelativeMouse(bool enabled) { SDL_SetRelativeMouseMode(enabled ? SDL_TRUE : SDL_FALSE); }
bool Input::IsRelativeMouse() { return SDL_GetRelativeMouseMode() == SDL_TRUE; }

void Input::BeginFrame() {
    s_prevKeys = s_keys;
    s_prevMouse = s_mouse;
    s_mouseDelta = glm::vec2(0.0f);
    s_scroll = 0.0f;
}

void Input::ProcessEvent(const SDL_Event& e) {
    switch (e.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            if (e.key.keysym.scancode < SDL_NUM_SCANCODES)
                s_keys[e.key.keysym.scancode] = (e.type == SDL_KEYDOWN);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (e.button.button < s_mouse.size())
                s_mouse[e.button.button] = (e.type == SDL_MOUSEBUTTONDOWN);
            break;
        case SDL_MOUSEMOTION:
            s_mousePos = {float(e.motion.x), float(e.motion.y)};
            s_mouseDelta += glm::vec2(float(e.motion.xrel), float(e.motion.yrel));
            break;
        case SDL_MOUSEWHEEL:
            s_scroll += e.wheel.preciseY;
            break;
        case SDL_WINDOWEVENT:
            // Avoid "stuck" keys when the window loses focus mid-press.
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                s_keys.fill(false);
                s_mouse.fill(false);
            }
            break;
        default:
            break;
    }
}

} // namespace ember
