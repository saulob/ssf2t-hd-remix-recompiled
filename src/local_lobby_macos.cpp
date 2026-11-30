#include "online_page.h"

#include <cfloat>

#include <imgui.h>

#include "localization/ui_text.h"
#include "updater/update_platform.h"

namespace ssf2t {

void OnlinePage::RunLobbyAction(const char* action) {
  const auto contents = trg::update::CurrentExecutablePath().parent_path().parent_path();
  const auto node = contents / "Helpers/node";
  const auto manager = contents / "Resources/lobby/local/manage-macos.js";
  const char* args[] = {node.c_str(), manager.c_str(), action, lobby_profile_.c_str(), nullptr};
  lobby_action_.reset(SDL_CreateProcess(args, false));
  if (!lobby_action_) {
    local_lobby_ = LocalLobby::kFailed;
    lobby_progress_ = nullptr;
  }
}

void OnlinePage::DrawLocalLobby(trg::Ui& ui) {
  int result = 0;
  if (lobby_action_ && SDL_WaitProcess(lobby_action_.get(), false, &result)) {
    local_lobby_ = static_cast<LocalLobby>(result);
    lobby_action_.reset();
    lobby_progress_ = nullptr;
    next_lobby_check_ = ImGui::GetTime() + 8;
  }
  if (!lobby_action_ && local_lobby_ != LocalLobby::kFailed && ImGui::GetTime() >= next_lobby_check_) {
    RunLobbyAction("status");
  }
  const char* help = "Only players on this Mac can connect.";
  const char* button = nullptr;
  switch (local_lobby_) {
    case LocalLobby::kChecking: help = "Checking local lobby..."; break;
    case LocalLobby::kStopped: button = "Start local lobby"; break;
    case LocalLobby::kRunning:
      help = "Running on this Mac. You can close the launcher.";
      button = "Stop local lobby";
      break;
    case LocalLobby::kExternal: help = "A local lobby is already running outside the launcher."; break;
    case LocalLobby::kOccupied: help = "Another service is using port 8791. Close it to start a local lobby."; break;
    default:
      help = "Could not manage the local lobby. Check local-lobby.log in your user data folder.";
      button = "Try again";
      break;
  }
  ui.Row("Local lobby", lobby_progress_ ? lobby_progress_ : help);
  if (!button) return;
  ImGui::BeginDisabled(lobby_action_ != nullptr);
  const bool clicked = local_lobby_ == LocalLobby::kStopped ? ui.AccentButton(button)
                                                           : ImGui::Button(Tr(button), ImVec2(-FLT_MIN, 0));
  ImGui::EndDisabled();
  if (clicked) {
    if (local_lobby_ == LocalLobby::kRunning) {
      lobby_progress_ = "Stopping local lobby...";
      RunLobbyAction("stop");
    } else if (local_lobby_ == LocalLobby::kStopped) {
      lobby_progress_ = "Starting local lobby...";
      RunLobbyAction("start");
    } else {
      local_lobby_ = LocalLobby::kChecking;
      RunLobbyAction("status");
    }
  }
}

}  // namespace ssf2t
