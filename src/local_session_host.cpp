#include "local_session_host.h"

#include <fstream>
#include <string>
#include <system_error>

#include <SDL3/SDL.h>

#include <rex/logging/log_category.h>
#include <rex/platform/native_window.h>
#include <rex/ui/ui_system.h>

#include "local_session.h"
#include "local_session_pads.h"
#include "local_session_window.h"
#include "relaunch.h"
#include "setting_access.h"

namespace ssf2t::local_session {
namespace {

// More than any display holds, so the game takes the whole half in its own shape.
constexpr int kGrowth = 16;

}  // namespace

void ApplySettings() {
  const Session* self = Current();
  if (!self) return;
  constexpr rex::SettingLayer kRuntime = rex::SettingLayer::kRuntime;
  for (const auto& [name, value] : InputSettings(*self)) SetSettingText(name, value, kRuntime);
  for (const auto& [name, value] : AudioSettings(*self)) SetSettingText(name, value, kRuntime);
  StartWindowed();
  REXLOG_INFO("Test instance ({}): {}, sound {}", kSupportMarker, PlayerName(*self), self->muted ? "off" : "on");
}

void StartWindowed() {
  if (Current()) SetSettingText("ui.fullscreen", "false", rex::SettingLayer::kRuntime);
}

void ClaimController() {
  if (const Session* self = Current()) REXLOG_INFO("Test instance: {}", StartPads(*self));
}

void ReleaseController() {
  if (Current()) StopPads();
}

void PlaceGameWindow(rex::ui::IUISystem& ui) {
  const Session* self = Current();
  if (!self) return;
  const auto native = ui.GetNativeWindow();
  SDL_Window* const window = native ? static_cast<SDL_Window*>(native->sdl) : nullptr;
  int width = 0;
  int height = 0;
  const bool placed = window && SDL_GetWindowSize(window, &width, &height) &&
                      PlaceWindow(window, self->slot(), width * kGrowth, height * kGrowth, true);
  if (!placed) REXLOG_INFO("Test instance: the game window keeps the system's position");
}

bool WriteProcessRecord(const std::filesystem::path& user_dir) {
  const Session* self = Current();
  if (!self) return true;
  const std::filesystem::path file = user_dir / kProcessRecord;
  std::filesystem::path temporary = file;
  temporary += ".new";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out << "player=" << self->player << "\npid=" << CurrentProcessId() << "\n";
    if (!out) return false;
  }
  std::error_code ec;
  std::filesystem::rename(temporary, file, ec);
  return !ec;
}

}  // namespace ssf2t::local_session
