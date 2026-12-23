// Cursor last-input behavior and window title tests: the state machine and controller filter with
// synthetic input, the title text and its wiring. The window calls need the running game.
// Run: ssf2t_window_host_tests

#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include "aspect_ratio.h"
#include "cursor_input.h"
#include "window_host.h"
#include "window_title.h"

using namespace ssf2t;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

std::string ReadSource(const char* name) {
  std::ifstream in(std::string(SSF2T_SRC_DIR) + "/" + name, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

std::string Between(const std::string& source, const char* from, const char* to) {
  const size_t start = source.find(from);
  if (start == std::string::npos) {
    return {};
  }
  const size_t end = source.find(to, start + 1);
  return source.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

rex::hid::PadState Pad(uint16_t buttons = 0, int16_t thumb_lx = 0, int16_t thumb_ly = 0,
                                int16_t thumb_rx = 0, int16_t thumb_ry = 0,
                                uint8_t left_trigger = 0, uint8_t right_trigger = 0) {
  rex::hid::PadState pad{};
  pad.buttons = buttons;
  pad.thumb_lx = thumb_lx;
  pad.thumb_ly = thumb_ly;
  pad.thumb_rx = thumb_rx;
  pad.thumb_ry = thumb_ry;
  pad.left_trigger = left_trigger;
  pad.right_trigger = right_trigger;
  return pad;
}

void TestCursorHider() {
  std::printf("cursor hider\n");
  const std::optional<bool> hide = false, show = true;

  CursorHider initial;
  CHECK(initial.visible());
  CHECK(initial.KeyboardActivity() == hide);
  CHECK(initial.ControllerActivity() == std::nullopt);

  CursorHider last;
  CHECK(last.MouseActivity() == std::nullopt);
  CHECK(last.KeyboardActivity() == hide);
  CHECK(last.ControllerActivity() == std::nullopt);
  CHECK(last.MouseActivity() == show);
  CHECK(last.ControllerActivity() == hide);

  CursorHider overlay;
  CHECK(overlay.KeyboardActivity() == hide);
  CHECK(overlay.SetOverlayOpen(true) == show);
  CHECK(overlay.SetOverlayOpen(false) == hide);
  CHECK(overlay.MouseActivity() == show);
  CHECK(overlay.SetOverlayOpen(true) == std::nullopt);
  CHECK(overlay.visible());

  CursorHider focus;
  CHECK(focus.ControllerActivity() == hide);
  CHECK(focus.SetFocused(false) == show);
  CHECK(focus.SetFocused(true) == hide);
  CHECK(focus.MouseActivity() == show);

  CursorHider combined;
  CHECK(combined.KeyboardActivity() == hide);
  CHECK(combined.SetOverlayOpen(true) == show);
  CHECK(combined.SetFocused(false) == std::nullopt);
  CHECK(combined.SetFocused(true) == std::nullopt);
  CHECK(combined.visible());
  CHECK(combined.SetOverlayOpen(false) == hide);
  CHECK(combined.MouseActivity() == show);
}

void TestControllerActivityFilter() {
  std::printf("controller activity filter\n");
  using namespace rex::hid;
  constexpr int kThumbDeadzone = ControllerActivityFilter::kThumbDeadzone;
  constexpr int kTriggerThreshold = ControllerActivityFilter::kTriggerThreshold;

  ControllerActivityFilter buttons;
  CHECK(!buttons.Update(Pad()));
  CHECK(buttons.Update(Pad(kPadA)));
  CHECK(!buttons.Update(Pad(kPadA)));
  CHECK(buttons.Update(Pad(kPadA | kPadB)));
  CHECK(!buttons.Update(Pad(kPadB)));
  CHECK(buttons.Update(Pad(kPadB | kPadDPadUp)));
  CHECK(!buttons.Update(Pad(kPadB)));
  CHECK(!buttons.Update(Pad()));

  ControllerActivityFilter thumbs;
  CHECK(!thumbs.Update(Pad()));
  CHECK(!thumbs.Update(Pad(0, kThumbDeadzone - 1, 0, 0, 0)));
  CHECK(thumbs.Update(Pad(0, kThumbDeadzone, 0, 0, 0)));
  CHECK(!thumbs.Update(Pad(0, kThumbDeadzone + 2000, 0, 0, 0)));
  CHECK(!thumbs.Update(Pad(0, 0, 0, 0, 0)));
  CHECK(thumbs.Update(Pad(0, 0, -kThumbDeadzone, 0, 0)));
  CHECK(!thumbs.Update(Pad(0, 0, -kThumbDeadzone, kThumbDeadzone - 1, 0)));
  CHECK(thumbs.Update(Pad(0, 0, -kThumbDeadzone, 0, kThumbDeadzone)));
  CHECK(!thumbs.Update(Pad(0, 0, -kThumbDeadzone, 0, kThumbDeadzone + 4000)));

  ControllerActivityFilter triggers;
  CHECK(!triggers.Update(Pad(0, 0, 0, 0, 0, kTriggerThreshold - 1, kTriggerThreshold - 1)));
  CHECK(triggers.Update(Pad(0, 0, 0, 0, 0, kTriggerThreshold, 0)));
  CHECK(!triggers.Update(Pad(0, 0, 0, 0, 0, kTriggerThreshold, 0)));
  CHECK(!triggers.Update(Pad()));
  CHECK(triggers.Update(Pad(0, 0, 0, 0, 0, 0, kTriggerThreshold)));

  ControllerActivityFilter drift;
  for (int16_t value : {0, 100, -100, 1000, -1000, kThumbDeadzone - 1, -(kThumbDeadzone - 1), 0}) {
    CHECK(!drift.Update(Pad(0, value, 0, 0, 0)));
  }
}

void TestWindowTitle() {
  std::printf("window title\n");
  const std::string game = kWindowTitle;
  const std::optional<std::string> resolution = "3360x1440";
  CHECK(WindowTitleText(std::nullopt, std::nullopt) == game);
  CHECK(WindowTitleText(resolution, std::nullopt) == game + " | 3360x1440");
  CHECK(WindowTitleText(std::nullopt, 60.0) == game + " | FPS: 60.00");
  CHECK(WindowTitleText(resolution, 60.0) == game + " | 3360x1440 | FPS: 60.00");
  CHECK(WindowTitleText(resolution, 59.94) == game + " | 3360x1440 | FPS: 59.94");
}

void TestRenderResolution() {
  std::printf("render resolution text\n");
  CHECK(RenderResolutionText(1, AspectRatio::k21x9) == "1680x720");
  CHECK(RenderResolutionText(2, AspectRatio::k21x9) == "3360x1440");
  CHECK(RenderResolutionText(3, AspectRatio::k21x9) == "5040x2160");
  CHECK(RenderResolutionText(4, AspectRatio::k21x9) == "6720x2880");
  CHECK(RenderResolutionText(2, AspectRatio::k16x9) == "2560x1440");
}

void TestWindowModes() {
  std::printf("window modes\n");
  // The same rule runs in Windowed and Borderless Fullscreen: the host must not gate hiding on the mode.
  const std::string host = ReadSource("window_host.cpp");
  CHECK(!Has(Between(host, "void UpdateCursor()", "void OnControllerActivity("), "IsFullscreen"));

  CursorHider windowed;
  CursorHider fullscreen;
  const std::optional<bool> hide = false, show = true;
  CHECK(windowed.ControllerActivity() == hide);
  CHECK(fullscreen.ControllerActivity() == hide);
  CHECK(windowed.MouseActivity() == show);
  CHECK(fullscreen.MouseActivity() == show);
}

void TestCursorWiring() {
  std::printf("cursor wiring\n");
  const std::string host = ReadSource("window_host.cpp");
  const std::string events = Between(host, "void OnInputEvent(rex::InputEvent& event) override", "private:");
  for (const char* type : {"case Type::kMotion:", "case Type::kButtonDown:", "case Type::kWheel:", "case Type::kKeyDown:"}) {
    CHECK(Has(events, type));
  }
  CHECK(Has(events, "g_cursor.MouseActivity();") && Has(events, "g_cursor.KeyboardActivity();"));
  CHECK(Has(Between(host, "void OnUIEvent(", "void OnInputEvent("), "g_cursor.SetFocused(g_ui.load()->IsFocused());"));
  CHECK(Has(host, "SetInputActivityCallback(OnControllerActivity)"));
  CHECK(Has(Between(host, "class HotkeyWatcher", "WindowHost window_host;"), "UpdateCursor();"));
  CHECK(Has(host, "GetImGuiIO().WantCaptureMouse"));
  CHECK(!Has(host, "kCursorHideDelay"));
  CHECK(!Has(host, "CursorHider::Clock"));
  CHECK(!Has(host, "last_motion_"));
  CHECK(!Has(host, "CursorTick"));

  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Has(app, "AttachWindowHost(ui, GetInput(),"));
  CHECK(Has(app, "DetachWindowHost();"));

  const std::string modal = ReadSource("modal_dialog.cpp");
  CHECK(Has(modal, "SetCursorOverlayOpen(true)"));
  CHECK(Has(modal, "SetCursorOverlayOpen(false)"));

  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(!Has(launcher, "AttachWindowHost"));
  CHECK(!Has(launcher, "SetCursorOverlayOpen"));
}

void TestInputActivityPatch() {
  std::printf("input activity patch\n");
  std::ifstream in(std::string(SSF2T_SRC_DIR) + "/../patches/rexglue-sdk/0045-input-activity-callback.patch",
                   std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  const std::string patch = text.str();
  CHECK(Has(patch, "SetInputActivityCallback"));
  CHECK(Has(patch, "NotifyInputActivity"));
  CHECK(Has(patch, "std::memcmp"));
  CHECK(Has(patch, "callback(pending.device, pending.synthetic, pending.state);"));
}

void TestWiring() {
  std::printf("render resolution title wiring\n");
  const std::string settings = ReadSource("settings.cpp");
  CHECK(Has(ReadSource("port_settings.h"), "REX_SETTING(bool, show_render_resolution, false"));
  CHECK(Has(settings, "\"ssf2t_show_render_resolution\","));  // saved and reset with the other game settings

  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(Has(launcher, "\"ssf2t_show_render_resolution\", false, \"Off\", \"On\""));
}

}  // namespace

int main() {
  TestCursorHider();
  TestControllerActivityFilter();
  TestWindowTitle();
  TestRenderResolution();
  TestWindowModes();
  TestCursorWiring();
  TestInputActivityPatch();
  TestWiring();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
