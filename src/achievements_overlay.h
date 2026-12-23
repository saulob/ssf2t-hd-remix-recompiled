#pragma once

#include <functional>

#include "achievement_icons.h"
#include "achievement_list.h"
#include "modal_dialog.h"

namespace rex::kernel {
class TitleRuntime;
}  // namespace rex::kernel

namespace rex::ui {
struct AchievementsStyle;
}  // namespace rex::ui

namespace ssf2t {

// The launcher's orange over ReXGlue's achievements colours.
void ApplyAchievementsStyle(rex::ui::AchievementsStyle& style);

// ReXGlue's achievements list, sized and centred for the viewport, with a B Back footer. The UI system owns it; it
// calls `closed` as it goes.
class AchievementsOverlay final : public ModalDialog {
 public:
  AchievementsOverlay(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title, std::function<void()> closed);

 protected:
  void DrawContent(ImGuiIO& io) override;
  void OnClose() override;

 private:
  rex::kernel::TitleRuntime& title_;
  AchievementIconCache icons_;
  std::function<void()> closed_;
  bool focused_ = false;
};

}  // namespace ssf2t
