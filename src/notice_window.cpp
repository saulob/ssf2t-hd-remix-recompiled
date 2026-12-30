#include "notice_window.h"

#include <map>
#include <string>

#include <SDL3/SDL.h>

#include <rex/logging/log_category.h>

namespace ssf2t {
namespace {

constexpr Sint32 kPollMs = 30;
constexpr Uint64 kHeldButtonNs = 300 * SDL_NS_PER_MS;

class NoticePads {
 public:
  NoticePads() {
    // The window may never be given the keyboard, and the controller must close it all the same.
    if (const char* before = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS)) background_ = before;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    started_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (!started_) {
      REXLOG_WARN("The graphics error window has no controller: {}", SDL_GetError());
      return;
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) Open(ids[i]);
    SDL_free(ids);
  }
  ~NoticePads() {
    for (const auto& [id, pad] : pads_) SDL_CloseGamepad(pad.device);
    if (started_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, background_.empty() ? nullptr : background_.c_str());
  }
  NoticePads(const NoticePads&) = delete;
  NoticePads& operator=(const NoticePads&) = delete;

  void Open(SDL_JoystickID id) {
    if (pads_.contains(id)) return;
    if (SDL_Gamepad* device = SDL_OpenGamepad(id)) pads_[id] = {device, SDL_GetTicksNS()};
  }
  void Close(SDL_JoystickID id) {
    const auto pad = pads_.find(id);
    if (pad == pads_.end()) return;
    SDL_CloseGamepad(pad->second.device);
    pads_.erase(pad);
  }
  // A button held since before the window is reported as pressed just after its controller is opened.
  bool PressedNow(const SDL_GamepadButtonEvent& press) const {
    const auto pad = pads_.find(press.which);
    return pad != pads_.end() && press.timestamp >= pad->second.opened + kHeldButtonNs;
  }
  void Update() const {
    if (started_) SDL_UpdateGamepads();
  }

 private:
  struct Pad {
    SDL_Gamepad* device;
    Uint64 opened;
  };

  bool started_ = false;
  std::string background_;
  std::map<SDL_JoystickID, Pad> pads_;
};

}  // namespace

void WaitForNoticeToClose(SDL_Window* window, const std::function<void()>& draw) {
  NoticePads pads;
  const SDL_WindowID id = SDL_GetWindowID(window);
  for (;;) {
    pads.Update();
    SDL_Event event;
    if (!SDL_WaitEventTimeout(&event, kPollMs)) continue;
    switch (event.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        return;
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (event.window.windowID == id) return;
        break;
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (pads.PressedNow(event.gbutton)) return;
        break;
      case SDL_EVENT_GAMEPAD_ADDED:
        pads.Open(event.gdevice.which);
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        pads.Close(event.gdevice.which);
        break;
      case SDL_EVENT_WINDOW_EXPOSED:
        draw();
        break;
      default:
        break;
    }
  }
}

}  // namespace ssf2t
