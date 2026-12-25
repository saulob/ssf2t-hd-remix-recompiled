// Bug report SSF2-PNZSUH: a state the keyboard or a controller has is the one the game's next read returns, on the SDK's
// input system with controllers in memory and the settings the port ships. Headless: no window and no real device.
// Run: ssf2t_input_source_latency_tests [--defect=<name in kDefects>]

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/app/app.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>

#include "native_checks.h"
#include "title_runtime_support.h"

using namespace ssf2t::test;

namespace {

enum class Defect { kNone, kKeyboardLate, kControllersLate, kSecondControllerLate, kFocusLossMissed };

constexpr char kKeyboard[] = "a read returns what the keyboard holds now";
constexpr char kFirstController[] = "a read returns what the first controller holds now";
constexpr char kSecondController[] = "a read returns what the second controller holds now";
constexpr char kShared[] = "a keyboard and a controller on one player are both read at once";
constexpr char kStall[] = "the first read after a stall returns the newest state";
constexpr char kReturns[] = "a controller that comes back is read at once";
constexpr char kFocus[] = "no key stays held after the window loses focus";

const DefectCase<Defect> kDefects[] = {
    {Defect::kKeyboardLate, "keyboard-late", {kKeyboard, kShared, kStall}, {kFirstController, kSecondController, kReturns}},
    {Defect::kControllersLate, "controllers-late", {kFirstController, kSecondController, kShared, kStall, kReturns}, {kKeyboard, kFocus}},
    {Defect::kSecondControllerLate, "second-controller-late", {kSecondController, kStall}, {kKeyboard, kFirstController, kShared, kReturns}},
    {Defect::kFocusLossMissed, "focus-loss-missed", {kFocus}, {kKeyboard, kFirstController, kSecondController, kShared, kStall}},
};
const DefectCase<Defect>* g_case = nullptr;
Defect g_defect = Defect::kNone;

struct Controller {
  bool connected = true;
  uint16_t now = 0, before = 0;
  void Set(uint16_t buttons) { before = std::exchange(now, buttons); }
};
std::array<Controller, 2> g_controllers;
uint64_t g_revision = 1;

class ControllerDriver final : public rex::hid::IInputDriver {
 public:
  std::string_view GetName() const override { return "test-controllers"; }
  rex::Result<void> Initialize(rex::IDriverContext&) override { return rex::Ok(); }
  void Shutdown() override {}
  rex::u64 GetDeviceRevision() const override { return g_revision; }
  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    out.clear();
    for (size_t i = 0; i < g_controllers.size(); ++i) {
      if (!g_controllers[i].connected) continue;
      rex::hid::PadDevice device;
      device.id.value = i + 1;
      device.name = "test controller";
      device.identity.xinput_slot = static_cast<int32_t>(i);
      out.push_back(std::move(device));
    }
  }
  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override {
    if (!Here(id)) return Gone();
    const Controller& controller = g_controllers[id.value - 1];
    const bool late = g_defect == Defect::kControllersLate || (g_defect == Defect::kSecondControllerLate && id.value == 2);
    rex::hid::PadState state;
    state.buttons = late ? controller.before : controller.now;
    return state;
  }
  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override {
    if (!Here(id)) return Gone();
    rex::hid::PadCapabilities capabilities;
    capabilities.supported.buttons = 0xFFFF;
    return capabilities;
  }
  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID id, const rex::hid::PadVibration&) override {
    if (!Here(id)) return Gone();
    return rex::Ok();
  }

 private:
  static bool Here(rex::hid::PadDeviceID id) {
    return id.value >= 1 && id.value <= g_controllers.size() && g_controllers[id.value - 1].connected;
  }
  static std::unexpected<rex::Error> Gone() {
    return std::unexpected(rex::Error(rex::ErrorCategory::kNotFound, "the test controller is not connected"));
  }
};

std::unique_ptr<rex::IDriver> CreateControllerDriver() { return std::make_unique<ControllerDriver>(); }

class ControllerProvider final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("test-controllers")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override { return kDrivers; }

 private:
  static constexpr std::array<rex::DriverRegistration, 1> kDrivers = {
      rex::DriverRegistration{rex::DriverType::kInput, "test-controllers", {}, &CreateControllerDriver}};
};

class InputApp final : public HeadlessApp {
 public:
  explicit InputApp(bool keyboard_own_user)
      : HeadlessApp("ssf2t_input_source_latency_tests"), keyboard_own_user_(keyboard_own_user) {}
  rex::hid::IInputSystem& input() { return GetInput(); }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.input = true;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    rex::hid::InputSettings& settings = GetInput().GetSettings();
    REX_TRY_VOID(settings.mnk_mode.SetText(rex::SettingLayer::kTitle, "true"));
    REX_TRY_VOID(settings.input_keyboard_own_user.SetText(rex::SettingLayer::kTitle, keyboard_own_user_ ? "true" : "false"));
    return settings.drivers.SetText(rex::SettingLayer::kTitle, "test-controllers");
  }
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    App::OnRegisterModules(modules);
    modules.push_back(&provider_);
  }

 private:
  ControllerProvider provider_;
  bool keyboard_own_user_;
};

struct Key {
  rex::VirtualKey key;
  uint16_t button;
};
constexpr Key kKeys[] = {
    {rex::VirtualKey::kW, rex::hid::kPadDPadUp},     {rex::VirtualKey::kS, rex::hid::kPadDPadDown},
    {rex::VirtualKey::kA, rex::hid::kPadDPadLeft},   {rex::VirtualKey::kD, rex::hid::kPadDPadRight},
    {rex::VirtualKey::kSpace, rex::hid::kPadA},      {rex::VirtualKey::kBack, rex::hid::kPadB},
    {rex::VirtualKey::kL, rex::hid::kPadX},          {rex::VirtualKey::kP, rex::hid::kPadY},
};
constexpr uint16_t kDirections[] = {0,
                                    rex::hid::kPadDPadUp,
                                    rex::hid::kPadDPadUp | rex::hid::kPadDPadRight,
                                    rex::hid::kPadDPadRight,
                                    rex::hid::kPadDPadDown | rex::hid::kPadDPadRight,
                                    rex::hid::kPadDPadDown,
                                    rex::hid::kPadDPadDown | rex::hid::kPadDPadLeft,
                                    rex::hid::kPadDPadLeft,
                                    rex::hid::kPadDPadUp | rex::hid::kPadDPadLeft};
constexpr uint16_t kButtons[] = {0, rex::hid::kPadA, 0, rex::hid::kPadB | rex::hid::kPadX, 0, rex::hid::kPadY, rex::hid::kPadA | rex::hid::kPadB};

// The periods differ by device, so no two of them hold the same buttons for long.
uint16_t Pattern(int tick, int device) {
  static constexpr int kDirectionTicks[] = {3, 2, 5}, kButtonTicks[] = {1, 3, 2};
  return static_cast<uint16_t>(kDirections[tick / kDirectionTicks[device] % std::size(kDirections)] |
                               kButtons[tick / kButtonTicks[device] % std::size(kButtons)]);
}

class Devices {
 public:
  explicit Devices(rex::hid::IInputSystem& input) : input_(input) {}

  void Set(uint16_t keyboard, uint16_t first, uint16_t second) {
    const uint16_t before = std::exchange(wanted_, keyboard);
    Send(g_defect == Defect::kKeyboardLate ? before : keyboard);
    g_controllers[0].Set(first);
    g_controllers[1].Set(second);
  }
  void Rest() {
    for (int i = 0; i < 2; ++i) Set(0, 0, 0);
  }
  void LoseFocus() {
    if (g_defect != Defect::kFocusLossMissed) Event(rex::InputEvent::Type::kFocusLost);
    held_ = wanted_ = 0;  // the keys go up in another window
  }
  void GainFocus() { Event(rex::InputEvent::Type::kFocusGained); }

  static constexpr int kNobody = -1;
  int Read(uint32_t user) {
    const auto reading = input_.GetState(user);
    if (!reading) return kNobody;
    const rex::hid::PadState& state = reading->state;
    int buttons = state.buttons;
    if (state.thumb_ly > kHalf) buttons |= rex::hid::kPadDPadUp;
    if (state.thumb_ly < -kHalf) buttons |= rex::hid::kPadDPadDown;
    if (state.thumb_lx < -kHalf) buttons |= rex::hid::kPadDPadLeft;
    if (state.thumb_lx > kHalf) buttons |= rex::hid::kPadDPadRight;
    return buttons;
  }

 private:
  static constexpr int kHalf = 16384;

  void Event(rex::InputEvent::Type type, rex::VirtualKey key = rex::VirtualKey::kNone) {
    rex::InputEvent event;
    event.type = type;
    event.key = key;
    input_.OnInputEvent(event);
  }
  void Send(uint16_t keys) {
    for (const Key& key : kKeys) {
      const bool down = keys & key.button;
      if (down != bool(held_ & key.button)) Event(down ? rex::InputEvent::Type::kKeyDown : rex::InputEvent::Type::kKeyUp, key.key);
    }
    held_ = keys;
  }

  rex::hid::IInputSystem& input_;
  uint16_t held_ = 0, wanted_ = 0;
};

constexpr int kTicks = 600;

void CheckOwnPlayers(Devices& devices) {
  static constexpr const char* kChecks[] = {kKeyboard, kFirstController, kSecondController};
  for (int tick = 0; tick < kTicks; ++tick) {
    devices.Set(Pattern(tick, 0), Pattern(tick, 1), Pattern(tick, 2));
    for (int user = 0; user < 3; ++user) {
      Expect(devices.Read(user) == Pattern(tick, user), kChecks[user], "tick " + std::to_string(tick));
    }
  }
  devices.Rest();
}

void CheckStalls(Devices& devices) {
  int tick = 0;
  for (const int missed : {1, 2, 3, 6}) {
    for (int read = 0; read < 60; ++read) {
      for (int i = 0; i <= missed; ++i, ++tick) devices.Set(Pattern(tick, 0), Pattern(tick, 1), Pattern(tick, 2));
      for (int user = 0; user < 3; ++user) {
        Expect(devices.Read(user) == Pattern(tick - 1, user), kStall,
               "player " + std::to_string(user + 1) + ", " + std::to_string(missed) + " ticks missed");
      }
    }
  }
  devices.Rest();
}

void CheckReturn(Devices& devices) {
  const auto connect = [](bool connected) {
    g_controllers[0].connected = connected;
    ++g_revision;
  };
  for (int round = 0; round < 4; ++round) {
    devices.Set(0, rex::hid::kPadA, 0);
    connect(false);
    Expect(devices.Read(1) == Devices::kNobody, kReturns, "the controller is gone");
    devices.Set(0, 0, 0);
    connect(true);
    devices.Set(0, rex::hid::kPadX, 0);
    Expect(devices.Read(1) == rex::hid::kPadX, kReturns, "round " + std::to_string(round));
    devices.Rest();
  }
}

void CheckFocus(Devices& devices) {
  for (int i = 0; i < 3; ++i) devices.Set(rex::hid::kPadA, 0, 0);
  devices.LoseFocus();
  Expect(devices.Read(0) == 0, kFocus, "without focus");
  devices.GainFocus();
  Expect(devices.Read(0) == 0, kFocus, "with focus again");
  for (int i = 0; i < 3; ++i) devices.Set(rex::hid::kPadB, 0, 0);
  Expect(devices.Read(0) == rex::hid::kPadB, kFocus, "a key pressed after it");
  devices.Rest();
}

void CheckOnePlayer(Devices& devices) {
  for (int tick = 0; tick < kTicks; ++tick) {
    devices.Set(Pattern(tick, 0), Pattern(tick, 1), Pattern(tick, 2));
    Expect(devices.Read(0) == (Pattern(tick, 0) | Pattern(tick, 1)), kShared, "tick " + std::to_string(tick));
  }
  devices.Rest();
}

bool RunLayout(bool keyboard_own_user) {
  g_controllers = {};
  ++g_revision;
  InputApp app(keyboard_own_user);
  if (!app.Start()) return false;
  Devices devices(app.input());
  devices.GainFocus();
  if (keyboard_own_user) {
    CheckOwnPlayers(devices);
    CheckStalls(devices);
    CheckReturn(devices);
    CheckFocus(devices);
  } else {
    CheckOnePlayer(devices);
  }
  return app.Shutdown() == 0;
}

bool RunLayouts() { return RunLayout(true) && RunLayout(false); }

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string option = argc > 1 ? argv[1] : "";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (argc > 2 || (argc > 1 && !g_case)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  FailIfStuck(std::chrono::seconds(60));

  if (!RunLayouts()) return SetupFailed("the input system");
  int baseline_failures = 0;
  if (g_case) {
    baseline_failures = g_failures;
    std::printf("with the defect\n");
    g_defect = g_case->defect;
    g_defective = true;
    if (!RunLayouts()) return SetupFailed("the input system with the defect");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return Verdict(g_case, baseline_failures);
}
