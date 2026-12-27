#pragma once

#include <cfloat>

#include <imgui.h>

#include "game_files.h"
#include "localization/ui_text.h"
#include "trg/launcher.h"

namespace ssf2t {

inline void GameFilesCard(trg::Ui& ui, const PlayCardText& card, bool playable) {
  ui.StatusCard(playable ? trg::Status::kReady : trg::Status::kAttention, card.title.c_str(),
                card.detail.empty() ? nullptr : card.detail.c_str());
}

struct PackageClicks {
  bool game = false;
  bool update = false;
};

inline PackageClicks PackageButtons(trg::Ui& ui, const GameButtons& buttons) {
  const auto button = [&ui](const std::string& label, bool installed) {
    return installed ? ImGui::Button(Tr(label).c_str(), ImVec2(-FLT_MIN, 0)) : ui.AccentButton(label.c_str());
  };
  PackageClicks clicks;
  clicks.game = button(buttons.game_label, buttons.game_installed);
  if (buttons.update_available) clicks.update = button(buttons.update_label, buttons.update_installed);
  return clicks;
}

}  // namespace ssf2t
