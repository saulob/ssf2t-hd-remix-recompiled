#pragma once

#include <chrono>
#include <deque>
#include <mutex>
#include <optional>

#include <rex/title.h>
#include <rex/ui/ui_system.h>

#include "achievement_icons.h"

namespace rex::kernel {
class TitleRuntime;
}  // namespace rex::kernel

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t {

// ReXGlue's unlock toast with the heading and the achievement name in the selected language. Create it on the UI
// thread once the title is loaded.
class AchievementToast final : public rex::ui::DialogBase {
 public:
  AchievementToast(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title);

  // Any thread.
  void Push(const rex::Achievement& achievement);

  bool Draw(ImGuiIO& io) override;

 private:
  static constexpr float kDisplaySeconds = 4.5f;

  struct PendingToast {
    rex::Achievement achievement;
    std::optional<std::chrono::steady_clock::time_point> visible_since;
  };

  rex::ui::IUISystem& ui_;
  std::mutex mutex_;
  std::deque<PendingToast> queue_;
  AchievementIconCache icons_;
};

}  // namespace ssf2t
