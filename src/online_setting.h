#pragma once

#include <cstdlib>

namespace ssf2t {

inline constexpr char kOnlineEnabledSetting[] = "ssf2t_online_enabled";
inline constexpr bool kDefaultOnlineEnabled = false;
inline constexpr char kOnlineEnabledLabel[] = "Online play";
inline constexpr char kOnlineEnabledHelp[] =
    "Lets the game's own Online Match menu create and join matches. Players meet through the online service; the "
    "fight itself runs directly between your PCs.";

inline constexpr char kOnlineNameSetting[] = "ssf2t_online_name";
inline constexpr char kDefaultOnlineNameValue[] = "Player";
inline constexpr char kOnlineNameLabel[] = "Online name";
inline constexpr char kOnlineNameHelp[] = "What other players see: up to 16 letters, digits, - or _.";

inline constexpr char kOnlineLobbySetting[] = "ssf2t_online_lobby_visible";
inline constexpr bool kDefaultOnlineLobby = false;
inline constexpr char kOnlineLobbyLabel[] = "Show me in Lobby";
inline constexpr char kOnlineLobbyOffHelp[] =
    "Turn on to let other players of this game see your Online name in the Lobby and send you a friend request.";
inline constexpr char kOnlineLobbyOnHelp[] =
    "Other players of this game can see your Online name, status, platform and game version in the Lobby and send you "
    "a friend request. Nothing else about you is shown.";

inline constexpr char kOnlinePingSetting[] = "ssf2t_online_ping_display";
inline constexpr bool kDefaultOnlinePing = false;
inline constexpr char kOnlinePingLabel[] = "Ping display";
inline constexpr char kOnlinePingHelp[] =
    "Shows the round trip to the other player in game. F3 switches it while playing.";

// Infinite Time changes the simulation both players run, so it cannot be used while Online play is on.
inline constexpr char kInfiniteTimeOnlineNotice[] = "Infinite Time is disabled while Online play is enabled.";
constexpr bool InfiniteTimeActive(bool setting, bool online_enabled) { return setting && !online_enabled; }
constexpr bool InfiniteTimeToggleAllowed(bool online_enabled) { return !online_enabled; }

inline constexpr char kOnlineUrlSetting[] = "ssf2t_online_url";
inline constexpr char kOnlineStunSetting[] = "ssf2t_online_stun";
inline constexpr char kOnlineUpnpSetting[] = "ssf2t_online_upnp";

// Developer only: shows the Netplay Test and Netplay Determinism Test controls in the launcher.
inline constexpr char kDeveloperControlsEnv[] = "SSF2T_DEVELOPER";

inline bool DeveloperControlsEnabled() {
  const char* value = std::getenv(kDeveloperControlsEnv);
  return value && *value && *value != '0';
}

}  // namespace ssf2t
