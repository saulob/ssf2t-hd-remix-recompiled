#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "aspect_ratio.h"
#include "fight_area_state.h"
#include "game_files.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "platform.h"
#include "settings.h"
#include "system_info.h"

// The machine and the game's hooks, which the settings code also talks to.
namespace ssf2t {
void ApplyAspectRatio(rex::SettingLayer) {}
void SetFightAreaFill(bool) {}
void SetInfiniteTimeEnabled(bool) {}
std::vector<GraphicsAdapter> ListGraphicsAdapters() { return {}; }
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {.index = 0, .name = "Test card", .known = true}; }
GameCheck CheckGameFiles(const std::filesystem::path&) {
  GameCheck check;
  check.state = GameFiles::kReady;
  check.guest = GuestVersion::kTitleUpdate023;
  return check;
}
std::string OsDescription() { return "Test system"; }
std::string CpuDescription() { return "Test processor"; }
int LogicalProcessorCount() { return 8; }
int UsableProcessorCount() { return 8; }
const char* GraphicsBackendName() { return "Test"; }
}  // namespace ssf2t
