#pragma once

#include <string>

struct ImGuiIO;

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t {

// The in-game Invite Player friend list and the prompt for a friend's invite.
void CreateInviteUi(rex::ui::IUISystem& ui);

// One notice of the online service, over the running game.
void DrawOnlineNotice(const std::string& text, const ImGuiIO& io);

}  // namespace ssf2t
