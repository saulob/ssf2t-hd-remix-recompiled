#pragma once

#include <string>

#include <rex/setting.h>

#include "match_end_fade_setting.h"
#include "netplay_setting.h"
#include "online_setting.h"

namespace ssf2t {

// The port's own settings. The player's files keep the flat names of the older ReXGlue settings (ssf2t_skip_intro and so
// on); setting_names.h maps them to these.
class PortSettings final : public rex::SettingOwner {
 public:
  PortSettings() : SettingOwner("ssf2t") {}

  REX_SETTING(bool, launcher, true, "Show the launcher before the game starts (hold Shift at start to force it)");
  REX_SETTING(bool, skip_launcher, false, "Skip the launcher once (set when the launcher restarts the game)");
  REX_SETTING(bool, skip_intro, false, "Start directly at the title screen");
  REX_SETTING(bool, show_fps, true, "Show the frame rate in the window title");
  REX_SETTING(bool, show_render_resolution, false, "Show the render resolution in the window title");
  REX_SETTING(bool, show_frame_counter, false, "Show the frame counter in the corner (F2 toggles it)");
  REX_SETTING(bool, detailed_logging, true, "Keep logs for normal sessions (crash logs are always preserved)");
  REX_SETTING(std::string, language, "en-US",
              "Game language: en-US, fr-FR, de-DE, it-IT, es-ES or pt-BR (sets kernel.user_language at start)");
  REX_SETTING(std::string, player_1_name, "Player 1", "Name shown in-game for local player 1");
  REX_SETTING(std::string, player_2_name, "Player 2", "Name shown in-game for local player 2");

  REX_SETTING(bool, fullscreen, true, "Start the game in borderless fullscreen");
  REX_SETTING(rex::i32, window_width, 0, "Window width in logical pixels, scaled by the display scale (0 = default)",
              rex::Range{0, 16384});
  REX_SETTING(rex::i32, window_height, 0, "Window height in logical pixels, scaled by the display scale (0 = default)",
              rex::Range{0, 16384});
  REX_SETTING(rex::i32, monitor, 0, "Display the game opens on (0 = default, 1 = primary, 2 and up = the others)",
              rex::Range{0, 16});

  REX_SETTING(std::string, graphics_adapter, "auto",
              "Graphics card: auto, or the index the backend's adapter setting takes (applied at start)");
  REX_SETTING(std::string, aspect_ratio, "16:9",
              "Aspect ratio chosen in the launcher: 16:9, 16:10, 21:9, 32:9, 4:3 or 5:4");
  REX_SETTING(std::string, fight_area, "original",
              "Fight area chosen in the launcher: original or fill_16_9 (removes the side bars of fights, Character "
              "Select and VS)");
  REX_SETTING(rex::i32, resolution_scale, 1, "Draw resolution scale of both axes", rex::Range{1, 8});
  REX_SETTING(rex::i32, internal_render_scale, 100,
              "Percent of the draw resolution the host render targets are drawn at: 100, 75 or 50");
  REX_SETTING(bool, msaa_compatibility, false,
              "Draw the game's 2x MSAA render targets with 4x MSAA, for GPUs or drivers whose native 2x MSAA misrenders "
              "(sets gpu.xenos.native_2x_msaa)");

  REX_SETTING(rex::i32, launcher_x, 0, "Launcher window left edge, written by the launcher");
  REX_SETTING(rex::i32, launcher_y, 0, "Launcher window top edge, written by the launcher");
  REX_SETTING(rex::i32, launcher_width, 0, "Launcher window restored width, written by the launcher");
  REX_SETTING(rex::i32, launcher_height, 0, "Launcher window restored height, written by the launcher");
  REX_SETTING(bool, launcher_maximized, false, "Launcher window was maximized when closed");
  REX_SETTING(bool, launcher_fullscreen, false, "Launcher was left in its own F11 fullscreen, written by the launcher");

  REX_SETTING(bool, infinite_time, false, "Prevents the fight timer from decreasing (F10 toggles it)");
  REX_SETTING(bool, enable_akuma, false, "Enable the original HD Remix Akuma without the secret input sequence");
  REX_SETTING(bool, akuma_bug_fixes, false,
              "Fix the unintended HD Remix Akuma behaviors documented by David Sirlin");
  REX_SETTING(std::string, cpu_palette, "remix",
              "Colors of CPU-controlled opponents in offline matches: remix, classic or random");
  REX_SETTING(bool, match_end_music_fade, kDefaultMatchEndFade,
              "Fades out the stage music when the last round of a match ends");
  REX_SETTING(bool, enable_ultra_fighters, false, "Enable Evil Ryu and Violent Ken as selectable fighters");

  REX_SETTING(bool, netplay_determinism_test, kDefaultNetplayDeterminism,
              "Developer: runs rollback save/load/resimulation checks during Local Versus matches");
  REX_SETTING(std::string, netplay_role, kDefaultNetplayRole,
              "Developer: plays one Local Versus fight against another instance over UDP: off, host or join");
  REX_SETTING(std::string, netplay_peer_address, kDefaultNetplayPeerAddress,
              "Developer: IPv4 address of the Host instance, used when the role is join");

  REX_SETTING(bool, online_enabled, kDefaultOnlineEnabled,
              "Online play: friends, and Online Match fights against them over the internet");
  REX_SETTING(std::string, online_name, kDefaultOnlineNameValue, "Name other players see during online play");
  REX_SETTING(bool, online_lobby_visible, kDefaultOnlineLobby,
              "Lists this player in the public Lobby so other players can send a friend request");
  REX_SETTING(bool, online_ping_display, kDefaultOnlinePing,
              "Shows the round trip to the other player during an online fight");
  REX_SETTING(std::string, online_connection_test, "",
              "UDP configuration of the last Connection test finished with Online play on, written by the launcher; "
              "empty: none since Online play was turned on");
};

// The one instance. The app registers it before the settings files are read and unregisters it on release. Writes name a
// layer: before the game launches, Set(value) goes below the player's file and is refused.
PortSettings& Settings();

}  // namespace ssf2t
