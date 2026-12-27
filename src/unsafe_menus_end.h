#pragma once

#include <chrono>
#include <utility>

#include <rex/app/app.h>
#include <rex/logging/log_category.h>

#include "localization/ui_text.h"
#include "menu_documents.h"
#include "relaunch.h"

namespace ssf2t {

// A new process shows the launcher and this one is ended after `limit` at the latest. Asked again, it starts nothing.
inline bool OpenLauncherAgain(bool& returning, std::chrono::milliseconds limit) {
  if (returning) {
    return true;
  }
  if (!RelaunchSelf(L"--launcher")) {
    REXLOG_ERROR("The launcher could not be opened again");
    return false;
  }
  REXLOG_INFO("Returning to the launcher in a new process");
  returning = true;
  LimitShutdown(limit);
  return true;
}

// The report comes from the game's thread; `post` runs `end` on the UI thread.
template <typename Post, typename End>
void WatchForUnsafeMenus(Post post, End end) {
  SetUnsafeMenuHandler([post = std::move(post), end = std::move(end)] { post(end); });
}

// The game must not go on: the player reads why, the launcher opens again and this process ends with code 1.
template <typename ShowError, typename ReturnToLauncher>
void EndForUnsafeMenuFiles(ShowError&& show_error, ReturnToLauncher&& return_to_launcher) {
  show_error(Tr("The menu files of the installed game are not the ones this program supports. Click Reinstall Game and "
                "select the game package."));
  return_to_launcher();
  rex::app::RequestShutdown(1);
}

}  // namespace ssf2t
