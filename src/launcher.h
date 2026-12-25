#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "user_data.h"

struct ImFont;
struct ImFontAtlas;
struct ImVec4;

namespace rex::filesystem {
class IFileSystemFactory;
}  // namespace rex::filesystem

namespace ssf2t {

class GameSettings;

struct LauncherPaths {
  std::filesystem::path game_dir;
  std::filesystem::path user_dir;
  std::filesystem::path settings_file;
  std::filesystem::path logs_dir;
  UserDataOutcome user_data_outcome = UserDataOutcome::kPortable;
  rex::filesystem::IFileSystemFactory* files = nullptr;  // reads the achievements out of the game files
};

struct LauncherCallbacks {
  std::function<void()> play;           // starts the game once the launcher has closed
  std::function<bool()> guest_changed;  // the installed game files now call for the other recompiled image
  std::function<bool()> restart;        // starts a new process with the saved settings; false if it could not
  std::function<void()> quit;
  std::function<bool()> stopping;       // the system asked the program to end
};

// `density` is the window's display scale, so text is rasterized for its real pixel size.
void LoadLauncherFonts(ImFontAtlas* atlas, float density);

// Re-rasterizes the launcher fonts in place when the window moves to a display with another scale.
void UpdateLauncherFonts(float density);

// The launcher's UI fonts, also used by the in-game overlays. Null when the system has none.
ImFont* LauncherRegularFont();
ImFont* LauncherSemiboldFont();

// The launcher's accent colour, used by the in-game overlays too.
ImVec4 LauncherAccent();

// Game files that are not ready always show the launcher: it is the only way to install them, so neither
// the player's "off" choice nor the relaunch flag can hide it.
inline bool LauncherWanted(bool game_ready, bool skip_once, bool shift_held, bool enabled) {
  if (!game_ready) {
    return true;
  }
  return !skip_once && (shift_held || enabled);
}

// Shown when the game files are not ready, when Shift is held, or unless the
// player turned it off. Not shown on the relaunch that starts the game.
bool ShouldShowLauncher(const std::filesystem::path& game_dir);

// Linux: SDL sees Shift only once the window has focus, so it is checked again then.
// Always false on Windows, where ShouldShowLauncher already saw it.
bool ShiftHeldAfterWindowOpened();

// Shows the launcher in a window of its own and returns once it has closed, with nothing of it left open. `settings`
// must have been captured. `renderer` is a value of --launcher-renderer. Returns why no window could be drawn.
std::optional<std::string> RunLauncher(const LauncherPaths& paths, GameSettings& settings, LauncherCallbacks callbacks,
                                       const std::string& renderer);

}  // namespace ssf2t
