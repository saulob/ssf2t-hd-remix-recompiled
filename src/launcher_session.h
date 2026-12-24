#pragma once

#include <utility>

namespace ssf2t {

enum class LauncherChoice { kNone, kPlay, kRestart, kQuit };

// How the launcher ends. The first choice stands, so a repeated Play never starts a second game.
class LauncherSession {
 public:
  LauncherChoice choice() const { return choice_; }
  bool open() const { return choice_ == LauncherChoice::kNone; }

  void Play() { Choose(LauncherChoice::kPlay); }
  void Quit() { Choose(LauncherChoice::kQuit); }

  // `start` starts the process that takes over and says whether it did. The launcher stays open when it did not.
  template <typename Start>
  bool Restart(Start&& start) {
    if (!open()) return choice_ == LauncherChoice::kRestart;
    if (!std::forward<Start>(start)()) return false;
    choice_ = LauncherChoice::kRestart;
    return true;
  }

 private:
  void Choose(LauncherChoice choice) {
    if (open()) choice_ = choice;
  }

  LauncherChoice choice_ = LauncherChoice::kNone;
};

}  // namespace ssf2t
