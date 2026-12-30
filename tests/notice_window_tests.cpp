// The Linux graphics error window (src/notice_window.cpp) on SDL's offscreen video driver: no desktop, no graphics card
// and no window on the screen. The controllers are SDL's virtual ones.
// Run: ssf2t_notice_window_tests [--defect=<name>]

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>

#include <SDL3/SDL.h>

#include "defect_proof.h"
#include "notice_window.h"

namespace {

using ssf2t::test::DefectProof;

constexpr char kSetup[] = "the offscreen window and the virtual controllers exist";
constexpr char kKeyboard[] = "a key closes the window";
constexpr char kMouse[] = "a mouse button closes the window";
constexpr char kCloseButton[] = "the window's own close button closes it, and another window's does not";
constexpr char kSystem[] = "the end of the session closes the window";
constexpr char kController[] = "a button of any controller closes the window";
constexpr char kLateController[] = "a controller connected while the window is open closes it";
constexpr char kHeld[] = "a button held since before the window does not close it";
constexpr char kPicture[] = "the picture is drawn again when the system asks";
constexpr char kGivenBack[] = "the controllers and the background setting are given back";

std::set<std::string> g_failed;
int g_checks = 0;

void Check(bool ok, const char* name) {
  ++g_checks;
  if (ok) return;
  if (g_failed.insert(name).second) std::printf("  FAIL: %s\n", name);
}

constexpr Uint64 kPressAfterNs = 700 * SDL_NS_PER_MS;
constexpr Uint64 kGiveUpNs = 3 * SDL_NS_PER_SECOND;

// SDL asks each open virtual controller for its state on the thread that waits, which is where the script runs.
class Pad {
 public:
  Pad() {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0001;
    desc.name = "SSF2T test pad";
    desc.userdata = this;
    desc.Update = [](void* self) { static_cast<Pad*>(self)->Script(); };
    id_ = SDL_AttachVirtualJoystick(&desc);
    joystick_ = id_ ? SDL_OpenJoystick(id_) : nullptr;
  }
  ~Pad() {
    if (joystick_) SDL_CloseJoystick(joystick_);
    if (id_) SDL_DetachVirtualJoystick(id_);
  }
  Pad(const Pad&) = delete;
  Pad& operator=(const Pad&) = delete;

  bool ok() const { return joystick_ != nullptr; }
  SDL_JoystickID id() const { return id_; }
  void PressLater() { press_at_ = SDL_GetTicksNS() + kPressAfterNs; }

 private:
  void Script() {
    if (!joystick_ || !press_at_ || SDL_GetTicksNS() < press_at_) return;
    press_at_ = 0;
    SDL_SetJoystickVirtualButton(joystick_, SDL_GAMEPAD_BUTTON_SOUTH, true);
  }

  SDL_JoystickID id_ = 0;
  SDL_Joystick* joystick_ = nullptr;
  Uint64 press_at_ = 0;
};

void Push(Uint32 type, const std::function<void(SDL_Event&)>& fill = {}) {
  SDL_Event event;
  SDL_zero(event);
  event.type = type;
  if (fill) fill(event);
  SDL_PushEvent(&event);
}

// True when the window closed by itself; otherwise the end of the session is what closes it, after kGiveUpNs.
bool Closes(SDL_Window* window, const std::function<void()>& draw = [] {}) {
  std::atomic<bool> gave_up = false;
  const SDL_TimerID limit = SDL_AddTimerNS(
      kGiveUpNs,
      [](void* flag, SDL_TimerID, Uint64) -> Uint64 {
        *static_cast<std::atomic<bool>*>(flag) = true;
        SDL_Event quit;
        SDL_zero(quit);
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        return 0;
      },
      &gave_up);
  ssf2t::WaitForNoticeToClose(window, draw);
  SDL_RemoveTimer(limit);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  return !gave_up;
}

void TestDesktopInput(SDL_Window* window) {
  Push(SDL_EVENT_KEY_DOWN);
  Check(Closes(window), kKeyboard);
  Push(SDL_EVENT_MOUSE_BUTTON_DOWN);
  Check(Closes(window), kMouse);
  Push(SDL_EVENT_WINDOW_CLOSE_REQUESTED, [&](SDL_Event& event) { event.window.windowID = SDL_GetWindowID(window); });
  Check(Closes(window), kCloseButton);
  Push(SDL_EVENT_WINDOW_CLOSE_REQUESTED, [&](SDL_Event& event) { event.window.windowID = SDL_GetWindowID(window) + 1; });
  Check(!Closes(window), kCloseButton);
  Push(SDL_EVENT_QUIT);
  Check(Closes(window), kSystem);
}

void TestController(SDL_Window* window) {
  Pad first;
  Pad second;
  Check(first.ok() && second.ok(), kSetup);
  first.PressLater();
  Check(Closes(window), kController);
  second.PressLater();
  Check(Closes(window), kController);
}

void TestControllerConnectedLater(SDL_Window* window) {
  std::unique_ptr<Pad> late;
  int drawn = 0;
  Push(SDL_EVENT_WINDOW_EXPOSED);
  const bool closed = Closes(window, [&] {
    ++drawn;
    late = std::make_unique<Pad>();
    late->PressLater();
  });
  Check(drawn == 1, kPicture);
  Check(drawn != 1 || (late && late->ok()), kSetup);
  Check(drawn != 1 || closed, kLateController);
}

void TestHeldButton(SDL_Window* window) {
  Pad pad;
  Check(pad.ok(), kSetup);
  Push(SDL_EVENT_GAMEPAD_BUTTON_DOWN, [&](SDL_Event& event) {
    event.gbutton.which = pad.id();
    event.gbutton.timestamp = SDL_GetTicksNS();
    event.gbutton.down = true;
  });
  Check(!Closes(window), kHeld);
}

void Walk() {
  SDL_Window* window = SDL_CreateWindow("notice", 520, 152, 0);
  Check(window != nullptr, kSetup);
  if (!window) return;
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  TestDesktopInput(window);
  TestController(window);
  TestControllerConnectedLater(window);
  TestHeldButton(window);
  const char* background = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
  Check(!SDL_WasInit(SDL_INIT_GAMEPAD) && (!background || std::string_view(background) != "1"), kGivenBack);
  SDL_DestroyWindow(window);
}

const DefectProof kProofs[] = {
    {"no_controller", {kController, kLateController}},
    {"late_controller_ignored", {kLateController}},
    {"held_button_closes", {kHeld}},
    {"any_window_closes", {kCloseButton}},
};

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1209/0x0001");
  SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
  // A virtual controller lasts only as long as SDL's joysticks.
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK)) {
    std::printf("SDL did not start: %s\n", SDL_GetError());
    return 1;
  }
  int code = 2;
  const std::string_view option = argc > 1 ? argv[1] : "";
  if (option.empty()) {
    Walk();
    std::printf("%d checks, %d failures\n", g_checks, int(g_failed.size()));
    code = g_failed.empty() ? 0 : 1;
  } else if (option.starts_with("--defect=")) {
    for (const DefectProof& proof : kProofs) {
      if (proof.name == option.substr(9)) code = ssf2t::test::ProveDefect(proof, Walk, g_failed);
    }
  }
  if (code == 2) std::printf("usage: ssf2t_notice_window_tests [--defect=<name>]\n");
  SDL_Quit();
  return code;
}
