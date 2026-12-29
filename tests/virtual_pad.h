#pragma once

// Controllers SDL makes up, for the suites that read them through the SDK's SDL3 driver. Physical ones are hidden from
// SDL, so nothing on this PC receives a command or a vibration.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/settings_registry.h>

#include "local_session_pads.h"
#include "title_runtime_support.h"

namespace ssf2t::test {

inline constexpr uint16_t kPadVendor = 0x1209;

// The name of a virtual controller's claim.
inline std::string Claim(uint16_t product) {
  char key[32];
  std::snprintf(key, sizeof key, "model:%04x:%04x", kPadVendor, product);
  return local_session::PadName(key);
}

// A controller SDL makes up; its product number tells which one the game is reading.
class VirtualPad {
 public:
  explicit VirtualPad(uint16_t product) : product_(product) {
    all.push_back(this);
    Attach();
  }
  ~VirtualPad() {
    Detach();
    std::erase(all, this);
  }
  VirtualPad(const VirtualPad&) = delete;
  VirtualPad& operator=(const VirtualPad&) = delete;

  void Attach() {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.vendor_id = kPadVendor;
    desc.product_id = product_;
    desc.name = "SSF2T test pad";
    desc.userdata = this;
    desc.Rumble = [](void* self, Uint16 low, Uint16 high) {
      if (low || high) ++static_cast<VirtualPad*>(self)->rumbles_;
      return true;
    };
    id_ = SDL_AttachVirtualJoystick(&desc);
    joystick_ = id_ ? SDL_OpenJoystick(id_) : nullptr;
  }
  void Detach() {
    if (!id_) return;
    SDL_CloseJoystick(joystick_);
    SDL_DetachVirtualJoystick(id_);
    SDL_UpdateJoysticks();
    id_ = 0;
    joystick_ = nullptr;
  }
  void Button(SDL_GamepadButton button, bool down) {
    SDL_SetJoystickVirtualButton(joystick_, button, down);
    SDL_UpdateJoysticks();
  }
  void Axis(SDL_GamepadAxis axis, Sint16 value) {
    SDL_SetJoystickVirtualAxis(joystick_, axis, value);
    SDL_UpdateJoysticks();
  }

  static inline std::vector<VirtualPad*> all;

  bool ok() const { return joystick_ != nullptr; }
  uint16_t product() const { return product_; }
  int rumbles() const { return rumbles_; }

 private:
  uint16_t product_;
  SDL_JoystickID id_ = 0;
  SDL_Joystick* joystick_ = nullptr;
  int rumbles_ = 0;
};

// The input settings the port ships and then the session's, as the program sets them. Without a session, normal play.
class SessionApp final : public HeadlessApp {
 public:
  SessionApp(const char* name, const local_session::Session* session) : HeadlessApp(name), session_(session) {}
  rex::hid::IInputSystem& input() { return GetInput(); }

  void Focus(bool focused) {
    rex::InputEvent event;
    event.type = focused ? rex::InputEvent::Type::kFocusGained : rex::InputEvent::Type::kFocusLost;
    GetInput().OnInputEvent(event);
  }
  void Key(rex::VirtualKey key, bool down) {
    rex::InputEvent event;
    event.type = down ? rex::InputEvent::Type::kKeyDown : rex::InputEvent::Type::kKeyUp;
    event.key = key;
    GetInput().OnInputEvent(event);
  }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.input = true;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry& registry) override {
    for (const char* shipped : {"hid.mnk_mode", "hid.input_keyboard_own_user"}) {
      REX_TRY_VOID(registry.SetText(rex::SettingLayer::kTitle, shipped, "true"));
    }
    // Another driver could open a physical controller.
    REX_TRY_VOID(registry.SetText(rex::SettingLayer::kTitle, "hid.drivers", "sdl3"));
    if (!session_) return rex::Ok();
    for (const auto& [name, value] : local_session::InputSettings(*session_)) {
      REX_TRY_VOID(registry.SetText(rex::SettingLayer::kRuntime, name, value));
    }
    return rex::Ok();
  }

 private:
  const local_session::Session* session_;
};

// Only the virtual controllers exist for SDL, so no device of this PC is opened.
inline bool OnlyVirtualControllers() {
  SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1209/0x0001,0x1209/0x0002,0x1209/0x0003");
  for (const char* driver : {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_RAWINPUT,
                             SDL_HINT_JOYSTICK_WGI, SDL_HINT_JOYSTICK_DIRECTINPUT}) {
    SDL_SetHint(driver, "0");
  }
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  // Held for the whole run: a virtual controller lasts only as long as SDL's joysticks.
  return SDL_InitSubSystem(SDL_INIT_JOYSTICK);
}

}  // namespace ssf2t::test
