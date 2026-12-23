#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>

#include "trg/settings.h"

#include "port_settings.h"
#include "setting_access.h"
#include "window_placement.h"

namespace ssf2t {

struct MonitorInfo;
class GameSettings;

// Allowing tearing is VSync Off. Each platform's presenter has its own setting for it.
#if defined(_WIN32)
inline constexpr char kTearingSetting[] = "d3d12_allow_variable_refresh_rate_and_tearing";
#else
inline constexpr char kTearingSetting[] = "vulkan_allow_present_mode_immediate";
#endif

// The player's settings file, loaded over the shipped ssf2t_hd_remix.toml.
inline std::filesystem::path PlayerSettingsPath(const std::filesystem::path& user_data_root) {
  return user_data_root / "settings.toml";
}
void LoadPlayerSettings(const std::filesystem::path& path);

// The settings below are ReXGlue's own, derived from the port's. ApplyStartupSettings sets every one of them; call it
// while the app configures, once the settings files and the command line are read. Several are read only once at start.
void ApplyStartupSettings();

// Sets gpu.xenos.native_2x_msaa from the launcher's Multisampling choice. Read when the title starts.
void ApplyMultisampling(rex::SettingLayer layer = rex::SettingLayer::kRuntime);

// Sets the guest video mode for ssf2t.aspect_ratio.
void ApplyAspectRatio(rex::SettingLayer layer);

// Sets kernel.user_language, which the title reads once at startup, from ssf2t.language.
void ApplyLanguage(rex::SettingLayer layer = rex::SettingLayer::kRuntime);

// Sets kernel.local_player_N_name from ssf2t.player_N_name.
void ApplyPlayerNames(rex::SettingLayer layer = rex::SettingLayer::kRuntime);

// Sets the guest hook for ssf2t.fight_area.
void ApplyFightArea();

// Sets the guest timer hook from ssf2t.infinite_time, which is ignored while ssf2t.online_enabled is on.
void ApplyInfiniteTime();

// Sets both draw resolution scales, the internal render scale and, on Windows, the D3D12 host render target path a
// reduced internal scale needs.
void ApplyRenderScale(rex::SettingLayer layer);

// Sets the backend's adapter from the launcher's Graphics card choice; Automatic leaves ReXGlue's own preference alone.
void ApplyGraphicsAdapter(rex::SettingLayer layer);

// Sets ReXGlue's window mode, display and size, which it takes in physical pixels, from the port's logical ones.
void ApplyWindow(rex::SettingLayer layer, float scale);

struct StartupWindowInfo {
  int selected_width = -1;
  int selected_height = -1;
  int configured_width = 0;
  int configured_height = 0;
  int output_width = 0;
  int output_height = 0;
  bool fullscreen = false;
  std::string controller;
};

// Logs the launcher's own selections separately from the effective runtime state, plus a crash-safe summary.
void LogStartupDiagnostics(const GameSettings& settings, const MonitorInfo& display, int monitor,
                           const std::filesystem::path& game_dir, const StartupWindowInfo& window);

// The launcher window placement loaded from the player file.
WindowPlacement SavedLauncherPlacement();
bool SavedLauncherFullscreen();

// Edits stay pending until Save() or Apply(), so nothing reaches the window while the launcher is open.
class GameSettings final : public trg::SettingsStore {
 public:
  // The settings file is TOML, so toggles are written as true and false.
  GameSettings() {
    true_value = "true";
    false_value = "false";
  }

  // Takes the settings in effect now as the saved state.
  void Capture(const std::filesystem::path& player_file, const std::filesystem::path& shipped_config);
  // Takes the settings that were not registered at Capture (the Xenos graphics settings).
  // Call once the graphics driver is loaded and before the launcher is shown.
  void CaptureLateRegistered();

  std::string Get(std::string_view key, std::string_view def = {}) const override;
  void Set(std::string_view key, std::string value) override;
  bool Save() override;
  // Writes the given values at once. Pending edits stay pending, and Reset never touches them.
  bool SaveNow(const SettingValues& values);
  void ResetToDefaults() override;

  // Sets the running game's settings that differ from the pending values.
  void Apply() const;

  // Records the window settings this process creates its window with.
  void MarkWindowCreated();
  // Whether the pending window size, monitor, VSync or graphics card needs a new process.
  bool WindowChanged() const;
  // Records the settings this process built its renderer with.
  void MarkRuntimeBuilt();
  // Whether a pending setting ReXGlue reads only while it starts needs a new process.
  bool RuntimeChanged() const;

 private:
  std::filesystem::path player_file_;
  std::filesystem::path shipped_config_;
  std::map<std::string, std::string> saved_;
  std::map<std::string, std::string> pending_;
  std::map<std::string, std::string> window_created_;
  std::map<std::string, std::string> runtime_built_;
  std::set<std::string> unregistered_;
};

// Flips ssf2t.infinite_time, applies it and saves it to the player file, where the launcher reads it. Does nothing
// and returns false while Online play is on.
bool ToggleInfiniteTime(GameSettings& settings);

}  // namespace ssf2t
