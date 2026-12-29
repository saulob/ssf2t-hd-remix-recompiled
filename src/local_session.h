#pragma once

// A test instance (tools/online-instances): one of two copies of this program on one PC, each with its own profile,
// controller, window and logs. It reaches the online service and its peers as normal play does. Without kPlayerEnv this
// is normal play and nothing here changes it.

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "window_placement.h"

namespace ssf2t::local_session {

inline constexpr char kPlayerEnv[] = "SSF2T_LOCAL_PLAYER";  // "1" or "2"
inline constexpr char kInputEnv[] = "SSF2T_LOCAL_INPUT";    // "keyboard", or "pad1" to "pad4"
inline constexpr char kMuteEnv[] = "SSF2T_LOCAL_MUTE";      // "1": the mixer runs, the output is silent
inline constexpr char kLogsEnv[] = "SSF2T_LOCAL_LOGS";

// tools/online-instances looks for this text in the program before it starts one.
inline constexpr char kSupportMarker[] = "ssf2t-online-instance/1";
inline constexpr char kProcessRecord[] = "instance.ini";  // in the profile: the process that uses it

struct Session {
  int player = 1;  // 1 is on the left, 2 on the right
  bool keyboard = false;
  uint32_t pad = 0;  // the controller, from 0
  bool muted = false;
  std::filesystem::path logs;

  int slot() const { return player - 1; }
};

struct Parsed {
  std::optional<Session> session;
  std::string problem;  // why the variables cannot be used; such a program must not start
};

// `get` returns a variable as UTF-8, empty when it is not set.
template <typename Get>
Parsed Parse(const Get& get) {
  const std::string player = get(kPlayerEnv);
  if (player.empty()) return {};
  const auto refuse = [](const char* name) {
    return Parsed{std::nullopt, std::string("The test instance has a wrong ") + name + "."};
  };
  Session session;
  if (player != "1" && player != "2") return refuse(kPlayerEnv);
  session.player = player[0] - '0';

  const std::string input = get(kInputEnv);
  if (input == "keyboard") {
    session.keyboard = true;
  } else if (input.size() == 4 && input.starts_with("pad") && input[3] >= '1' && input[3] <= '4') {
    session.pad = uint32_t(input[3] - '1');
  } else {
    return refuse(kInputEnv);
  }

  session.muted = get(kMuteEnv) == "1";

  const std::string logs = get(kLogsEnv);
  session.logs = std::filesystem::path(std::u8string(logs.begin(), logs.end()));
  if (!session.logs.is_absolute()) return refuse(kLogsEnv);

  return {session, {}};
}

inline std::string EnvironmentUtf8(const char* name) {
#if defined(_WIN32)
  const std::wstring wide_name(name, name + std::char_traits<char>::length(name));
  wchar_t* value = nullptr;
  size_t size = 0;
  const auto error = _wdupenv_s(&value, &size, wide_name.c_str());
  const std::unique_ptr<wchar_t, decltype(&std::free)> owned(value, &std::free);
  if (error != 0 || !value) return {};
  const std::u8string utf8 = std::filesystem::path(value).u8string();
  return std::string(utf8.begin(), utf8.end());
#else
  const char* value = std::getenv(name);
  return value ? std::string(value) : std::string();
#endif
}

inline const Parsed& FromEnvironment() {
  static const Parsed parsed = Parse(EnvironmentUtf8);
  return parsed;
}

// The local session this process belongs to, or null.
inline const Session* Current() {
  const Parsed& parsed = FromEnvironment();
  return parsed.session ? &*parsed.session : nullptr;
}

// The profile and the logs of a player are side by side, so no other folder is ever taken for its profile, the user's own
// one included.
inline bool IsOwnProfile(const Session& session, const std::filesystem::path& user_dir) {
  const std::filesystem::path profile = user_dir.lexically_normal(), logs = session.logs.lexically_normal();
  return profile.is_absolute() && profile != logs && profile.parent_path() == logs.parent_path();
}

inline std::string PlayerName(const Session& session) { return "Player " + std::to_string(session.player); }

inline std::string Title(std::string_view title, const Session* session) {
  return session ? "SSF2T HD Remix - " + PlayerName(*session) : std::string(title);
}

// Two instances share this PC's UDP ports with whatever else runs on it, so one that finds both usual ones held takes
// any free one, which the lobby is then told. Normal play keeps its two ports.
template <typename Socket>
bool TakeSparePort(Socket& socket, const Session* self, bool loopback_only = false) {
  return self && socket.Open({0}, loopback_only);
}

// The controller this player claimed (local_session_pads): SDL's id, and its XInput slot when it has one.
inline std::atomic<uint32_t> g_claimed_pad{0};
inline std::atomic<int> g_claimed_xinput_slot{-1};

// Which XInput controllers the launcher and the overlays navigate with: every one, or only this player's.
inline bool NavigatesWithPad(const Session* self, size_t slot) {
  return !self || (!self->keyboard && g_claimed_xinput_slot == int(slot));
}
inline bool NavigatesInBackground(const Session* self) { return self && !self->keyboard; }

// Every device this player opens is the game's user 0 and the other users are empty. A controller is read with or
// without the focus, the keyboard with it only. Another driver would read past the claim.
inline std::vector<std::pair<const char*, const char*>> InputSettings(const Session& self) {
  const char* const keyboard = self.keyboard ? "true" : "false";
  const char* const background = self.keyboard ? "false" : "true";
  return {{"hid.drivers", "sdl3"},
          {"hid.shared_pads", "true"},
          {"hid.input_keyboard_own_user", "false"},
          {"hid.mnk_mode", keyboard},
          {"hid.background_input", background}};
}

// The silent game is muted at the output alone, so its sound runs as the heard one's, and focus changes neither.
inline std::vector<std::pair<const char*, const char*>> AudioSettings(const Session& self) {
  std::vector<std::pair<const char*, const char*>> settings{{"apu.mute_unfocused", "false"}};
  if (self.muted) settings.emplace_back("apu.mute", "true");
  return settings;
}

struct Borders {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
};

// The client area of a player's window: player 1 on the left half of the work area and player 2 on the right, at most
// `width` by `height`, with the window's borders inside that half. `keep_shape` shrinks both sides together.
inline Rect ClientArea(const Rect& work, int slot, const Borders& borders, int width, int height, bool keep_shape) {
  const int half = work.width() / 2;
  // Parenthesized: some callers include windows.h with its min and max macros.
  const int most_width = (std::max)(1, half - borders.left - borders.right);
  const int most_height = (std::max)(1, work.height() - borders.top - borders.bottom);
  int client_width = (std::min)(width, most_width);
  int client_height = (std::min)(height, most_height);
  if (keep_shape && width > 0 && height > 0) {
    const double scale = (std::min)({1.0, double(most_width) / width, double(most_height) / height});
    client_width = int(width * scale);
    client_height = int(height * scale);
  }
  const int left = work.left + slot * half + borders.left + (most_width - client_width) / 2;
  const int top = work.top + borders.top + (most_height - client_height) / 2;
  return {left, top, left + client_width, top + client_height};
}

// Half a display is narrow for the launcher at 150 % and more, so its text shrinks with the window, in steps.
inline float LauncherScale(float display_scale, int window_width) {
  constexpr int kComfortableWidth = 1024;
  const float fitting = float(window_width * 4 / kComfortableWidth) / 4.0f;
  return (std::min)(display_scale, (std::max)(1.0f, fitting));
}

}  // namespace ssf2t::local_session
