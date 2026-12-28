#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ssf2t {

struct ApplicationIdentity {
  std::string product;
  std::string version;
  std::string build_config;
  std::string architecture;
  std::string sdk;
  std::string backend;
};

struct RuntimeIdentity {
  std::string stamp;  // rex::GetBuildStamp() of the module that is loaded
  std::string patches;
  std::string fingerprint;
  std::string guest_code;  // the ReXGlue version that generated it
  std::string images;
};

struct SystemIdentity {
  std::string os;
  std::string cpu;
  int logical_processors = 0;
  int usable_processors = 0;
  bool affinities_ignored = true;
};

struct GraphicsAdapterIdentity {
  std::string selected;
  std::string resolved;
  int adapter = -1;
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  bool resolved_known = false;
};

struct DisplayIdentity {
  int monitor = 0;
  int width = 0;
  int height = 0;
  int refresh_hz = 0;
  int scale_percent = 100;
  bool fullscreen = false;
  int configured_width = 0;
  int configured_height = 0;
  int output_width = 0;
  int output_height = 0;
  std::string aspect;
};

struct GameIdentity {
  uint32_t title_id = 0;
  std::string executable;
  std::string version;
  uint64_t size = 0;
  std::string sha256;
  std::string fingerprint;
  std::string status;
  std::string update_version;  // the version default.xexp updates the game to
  std::string update_fingerprint;
  std::string update_sha256;
};

struct LauncherDisplayIdentity {
  std::string mode;
  std::string window_size;
  std::string monitor;
  std::string aspect_ratio;
  std::string presentation;
  std::string vsync;
};

struct LauncherGameplayIdentity {
  std::string language;
  std::string skip_intro;
  std::string frame_rate_in_title;
  std::string render_resolution_in_title;
  std::string frame_counter;
  std::string fight_area;
};

struct LauncherGraphicsIdentity {
  std::string graphics_card;
  std::string render_resolution;
  std::string internal_render_resolution;
  std::string anti_aliasing;
  std::string multisampling;
  std::string texture_filtering;
};

struct GameplayIdentity {
  std::string simulation;
  std::string present;
};

struct GraphicsIdentity {
  int render_percent = 100;
  int render_width = 0;
  int render_height = 0;
  int guest_width = 0;
  int guest_height = 0;
  int host_quarters = 0;
  int resolve_scale = 0;
  std::string msaa;
  std::string anti_aliasing;
  std::string texture_filtering;
  std::string render_target_path;
};

struct InputIdentity {
  std::string keyboard_mode;
  std::string controller;
};

struct StartupDiagnostics {
  LauncherDisplayIdentity launcher_display;
  LauncherGameplayIdentity launcher_gameplay;
  LauncherGraphicsIdentity launcher_graphics;
  SystemIdentity system;
  GraphicsAdapterIdentity gpu;
  DisplayIdentity display;
  GameIdentity game;
  GameplayIdentity gameplay;
  GraphicsIdentity graphics;
  InputIdentity input;
};

std::string FormatApplicationVersion(const ApplicationIdentity& identity);
std::string FormatBuildIdentity(const ApplicationIdentity& identity);
std::string FormatRuntimeIdentity(const RuntimeIdentity& runtime, const ApplicationIdentity& identity);
std::vector<std::string> FormatStartupDiagnostics(const StartupDiagnostics& diagnostics);

// File name without any folder part, so a diagnostic never carries an absolute path.
std::string FileNameOnly(std::string_view path);

// With this many the runtime can give each of the console's processors one of the host's. By default it does not.
inline constexpr int kProcessorsForGuestThreads = 6;
std::string ProcessorsText(int logical, int usable, bool affinities_ignored);

std::string PresentationText(bool vsync_off);
std::string FormatCleanExit(std::string_view uptime);

}  // namespace ssf2t
