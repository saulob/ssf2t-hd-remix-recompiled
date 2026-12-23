#pragma once

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t {

// The in-game Invite Player friend list and the prompt for a friend's invite.
void CreateInviteUi(rex::ui::IUISystem& ui);

}  // namespace ssf2t
