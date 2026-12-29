#include "local_session_pads.h"

#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>

#include <SDL3/SDL.h>

#include "online/instance.h"

namespace ssf2t::local_session {
namespace {

// No SDL call is made under it: the event filter runs with SDL's joystick lock held.
std::mutex g_mutex;
std::optional<PadOwner> g_owner;
std::unique_ptr<online::InstanceLock> g_claim;
std::set<SDL_JoystickID> g_let_through;
bool g_events = false;

std::string Key(SDL_JoystickID id) {
  if (const char* path = SDL_GetGamepadPathForID(id); path && *path) return path;
  // Without a path only the model is left, which two of a kind share.
  char model[32];
  std::snprintf(model, sizeof model, "model:%04x:%04x", SDL_GetGamepadVendorForID(id), SDL_GetGamepadProductForID(id));
  return model;
}

struct Pads {
  std::vector<SDL_JoystickID> ids;
  std::vector<std::string> keys;
};

Pads ConnectedPads() {
  Pads pads;
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  for (int i = 0; ids && i < count; ++i) {
    pads.ids.push_back(ids[i]);
    pads.keys.push_back(Key(ids[i]));
  }
  SDL_free(ids);
  return pads;
}

void Claimed(SDL_JoystickID id, const std::string& key) {
  int slot = -1;
  if (key.starts_with("XInput#") && key.size() == 8 && key[7] >= '0' && key[7] <= '3') slot = key[7] - '0';
  g_claimed_xinput_slot = slot;
  g_claimed_pad = id;
}

// The runtime opens a controller only when SDL says one was added, so it sees none but this player's.
bool SDLCALL Filter(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_GAMEPAD_ADDED) {
    const SDL_JoystickID id = event->gdevice.which;
    const std::string key = Key(id);
    const Pads pads = ConnectedPads();
    const std::lock_guard lock(g_mutex);
    if (!g_owner || !g_owner->Takes(key, pads.keys)) return false;
    g_let_through.insert(id);
    Claimed(id, key);
    return true;
  }
  if (event->type == SDL_EVENT_GAMEPAD_REMOVED) {
    const SDL_JoystickID id = event->gdevice.which;
    const std::lock_guard lock(g_mutex);
    if (g_let_through.erase(id) == 0) return false;
    uint32_t mine = id;
    g_claimed_pad.compare_exchange_strong(mine, 0);
  }
  return true;
}

}  // namespace

std::string StartPads(const Session& self) {
  const std::filesystem::path folder = self.logs.parent_path().parent_path() / "pads";
  {
    const std::lock_guard lock(g_mutex);
    g_owner.emplace(self.keyboard ? -1 : int(self.pad), [folder](const std::string& key) {
      auto claim = online::InstanceLock::TryAcquire(folder / PadName(key));
      if (!claim) return false;
      g_claim = std::move(claim);
      return true;
    });
  }
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  g_events = g_events || SDL_InitSubSystem(SDL_INIT_EVENTS);
  const bool listing = g_events && !self.keyboard && SDL_InitSubSystem(SDL_INIT_GAMEPAD);
  std::string report = self.keyboard ? "keyboard; every controller is left alone" : "";
  if (listing) {
    const Pads pads = ConnectedPads();
    std::string held;
    {
      const std::lock_guard lock(g_mutex);
      g_owner->Choose(pads.keys);
      held = g_owner->held();
    }
    for (size_t i = 0; i < pads.ids.size(); ++i) {
      if (pads.keys[i] != held) continue;
      Claimed(pads.ids[i], held);
      report = "controller " + PadName(held) + " of " + std::to_string(pads.ids.size());
    }
  }
  // Setting the filter drops the queued events, which nothing has read yet.
  SDL_SetEventFilter(Filter, nullptr);
  if (listing) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
  if (!report.empty()) return report;
  const std::lock_guard lock(g_mutex);
  return g_owner->ambiguous() ? "two controllers cannot be told apart, so neither is assigned"
                              : "no controller is free for this player yet";
}

void ReleaseClaim() {
  const std::lock_guard lock(g_mutex);
  g_owner.reset();
  g_claim.reset();
}

void StopPads() {
  SDL_SetEventFilter(nullptr, nullptr);
  ReleaseClaim();
  {
    const std::lock_guard lock(g_mutex);
    g_let_through.clear();
  }
  g_claimed_pad = 0;
  g_claimed_xinput_slot = -1;
  if (std::exchange(g_events, false)) SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

}  // namespace ssf2t::local_session
