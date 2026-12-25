#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>

namespace ssf2t {

// The flat names settings.toml, ssf2t_hd_remix.toml and older command lines use, and the setting each one names now. An
// empty target marks a name nothing reads any more.
struct SettingAlias {
  std::string_view flat;
  std::string_view name;
};

inline constexpr auto kSettingAliases = std::to_array<SettingAlias>({
    {"ssf2t_launcher", "ssf2t.launcher"},
    {"ssf2t_skip_launcher", "ssf2t.skip_launcher"},
    {"ssf2t_skip_intro", "ssf2t.skip_intro"},
    {"ssf2t_show_fps", "ssf2t.show_fps"},
    {"ssf2t_show_render_resolution", "ssf2t.show_render_resolution"},
    {"ssf2t_show_frame_counter", "ssf2t.show_frame_counter"},
    {"ssf2t_language", "ssf2t.language"},
    {"ssf2t_player_1_name", "ssf2t.player_1_name"},
    {"ssf2t_player_2_name", "ssf2t.player_2_name"},
    {"ssf2t_graphics_adapter", "ssf2t.graphics_adapter"},
    {"ssf2t_aspect_ratio", "ssf2t.aspect_ratio"},
    {"ssf2t_fight_area", "ssf2t.fight_area"},
    {"ssf2t_internal_render_scale", "ssf2t.internal_render_scale"},
    {"ssf2t_msaa_compatibility", "ssf2t.msaa_compatibility"},
    {"ssf2t_launcher_x", "ssf2t.launcher_x"},
    {"ssf2t_launcher_y", "ssf2t.launcher_y"},
    {"ssf2t_launcher_width", "ssf2t.launcher_width"},
    {"ssf2t_launcher_height", "ssf2t.launcher_height"},
    {"ssf2t_launcher_maximized", "ssf2t.launcher_maximized"},
    {"ssf2t_launcher_fullscreen", "ssf2t.launcher_fullscreen"},
    {"ssf2t_infinite_time", "ssf2t.infinite_time"},
    {"ssf2t_enable_akuma", "ssf2t.enable_akuma"},
    {"ssf2t_akuma_bug_fixes", "ssf2t.akuma_bug_fixes"},
    {"ssf2t_cpu_palette", "ssf2t.cpu_palette"},
    {"ssf2t_match_end_music_fade", "ssf2t.match_end_music_fade"},
    {"ssf2t_enable_ultra_fighters", "ssf2t.enable_ultra_fighters"},
    {"ssf2t_netplay_determinism_test", "ssf2t.netplay_determinism_test"},
    {"ssf2t_netplay_role", "ssf2t.netplay_role"},
    {"ssf2t_netplay_peer_address", "ssf2t.netplay_peer_address"},
    {"ssf2t_online_enabled", "ssf2t.online_enabled"},
    {"ssf2t_online_name", "ssf2t.online_name"},
    {"ssf2t_online_lobby_visible", "ssf2t.online_lobby_visible"},
    {"ssf2t_online_ping_display", "ssf2t.online_ping_display"},
    {"ssf2t_online_connection_test", "ssf2t.online_connection_test"},
    {"detailed_logging", "ssf2t.detailed_logging"},
    {"fullscreen", "ssf2t.fullscreen"},
    {"window_width", "ssf2t.window_width"},
    {"window_height", "ssf2t.window_height"},
    {"monitor", "ssf2t.monitor"},
    {"resolution_scale", "ssf2t.resolution_scale"},

    {"video_mode_width", "ui.video_mode_width"},
    {"video_mode_height", "ui.video_mode_height"},
    {"vsync", "gpu.vsync"},
    {"anisotropic_override", "gpu.anisotropic_override"},
    {"present_letterbox", "gpu.xenos.present_letterbox"},
    {"swap_post_effect", "gpu.xenos.swap_post_effect"},
    {"native_2x_msaa", "gpu.xenos.native_2x_msaa"},
    {"d3d12_adapter", "gpu.d3d12.adapter"},
    {"vulkan_device", "gpu.vulkan.device"},
    {"render_target_path_d3d12", "gpu.d3d12.render_target_path"},
    {"render_target_path_vulkan", "gpu.vulkan.render_target_path"},
    {"d3d12_allow_variable_refresh_rate_and_tearing", "gpu.d3d12.allow_tearing"},
    {"vulkan_allow_present_mode_immediate", "gpu.vulkan.allow_present_mode_immediate"},

    {"mnk_mode", "hid.mnk_mode"},
    {"input_keyboard_own_user", "hid.input_keyboard_own_user"},
    {"hid_mappings_file", "hid.sdl.mappings_file"},
    {"user_language", "kernel.user_language"},
    {"license_mask", "kernel.license_mask"},
    {"local_player_1_name", "kernel.local_player_1_name"},
    {"local_player_2_name", "kernel.local_player_2_name"},
    {"local_player_3_name", "kernel.local_player_3_name"},
    {"local_player_4_name", "kernel.local_player_4_name"},

    {"gpu_plugin", ""},
    {"ssf2t_cheat_unlock_hidden_characters", ""},
});

// The prefix this port's own settings had before the first release.
inline constexpr std::string_view kOldPrefix = "hcu_";
inline constexpr std::string_view kPrefix = "ssf2t_";

inline std::span<const SettingAlias> SettingAliases() { return kSettingAliases; }

// The name of the same setting with the current prefix. A name that was never one of them comes back unchanged.
inline std::string CurrentPrefixName(std::string_view key) {
  if (key.starts_with(kOldPrefix)) {
    const std::string current = std::string(kPrefix) + std::string(key.substr(kOldPrefix.size()));
    if (std::ranges::find(kSettingAliases, current, &SettingAlias::flat) != kSettingAliases.end()) {
      return current;
    }
  }
  return std::string(key);
}

inline bool HasOldPrefix(std::string_view key) { return CurrentPrefixName(key) != key; }

// The current name of a stored one; names that are already current come back unchanged.
inline std::string CanonicalSettingName(std::string_view stored) {
  const std::string key = CurrentPrefixName(stored);
  const auto found = std::ranges::find(kSettingAliases, key, &SettingAlias::flat);
  if (found != kSettingAliases.end()) {
    return std::string(found->name);
  }
  return key.starts_with("keybind_") ? "hid." + key : key;
}

}  // namespace ssf2t
