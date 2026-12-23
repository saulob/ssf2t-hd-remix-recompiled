#pragma once

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t {

// The game's own message boxes as an overlay like the achievements list: centred, the focused button marked, A or
// Enter chooses, B or Escape cancels, the mouse still clicks. Opens when no other overlay is up.
void CreateMessageBoxUi(rex::ui::IUISystem& ui);

}  // namespace ssf2t
