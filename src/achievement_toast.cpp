#include "achievement_toast.h"

#include <algorithm>

#include <imgui.h>

#include <rex/kernel/title_runtime.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include "localization/ui_text.h"

namespace ssf2t {

AchievementToast::AchievementToast(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title) : ui_(ui) {
  const auto xdbf = title.GetTitleXDBF();
  if (!xdbf) return;
  for (const auto& raw : xdbf->GetAchievements()) icons_.AddFromXdbf(*xdbf, uint32_t(raw.image_id));
}

void AchievementToast::Push(const rex::Achievement& achievement) {
  std::lock_guard<std::mutex> lock(mutex_);
  queue_.push_back({achievement, std::nullopt});
}

bool AchievementToast::Draw(ImGuiIO& io) {
  const auto now = std::chrono::steady_clock::now();

  PendingToast toast;
  float age = 0.0f;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    while (!queue_.empty()) {
      if (!queue_.front().visible_since) {
        queue_.front().visible_since = now;
      }
      age = std::chrono::duration<float>(now - *queue_.front().visible_since).count();
      if (age >= kDisplaySeconds) {
        queue_.pop_front();
      } else {
        break;
      }
    }
    if (queue_.empty()) {
      return true;
    }
    toast = queue_.front();
  }

  float alpha = 1.0f;
  if (age < 0.3f) {
    alpha = age / 0.3f;
  } else if (age > kDisplaySeconds - 0.5f) {
    alpha = (kDisplaySeconds - age) / 0.5f;
  }
  alpha = std::max(0.0f, std::min(1.0f, alpha));

  const rex::ui::Metrics& metrics = ui_.GetStyle().metrics;
  const rex::ui::ToastStyle& style = ui_.GetStyle().toast;
  const float pad = metrics.toast_padding;
  const float width = metrics.toast_width;
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - width - pad, io.DisplaySize.y - metrics.toast_stack_height - pad),
                          ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(width, metrics.toast_height), ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(metrics.window_alpha.toast * alpha);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs;
  const auto faded = [alpha](rex::ui::Color c) { return ToImVec4(c.WithAlpha(c.a * alpha)); };

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, metrics.toast_rounding);
  ImGui::PushStyleColor(ImGuiCol_Text, faded(style.text));
  if (ImGui::Begin("##ach_toast", nullptr, flags)) {
    if (UiTexture* icon = icons_.GetIcon(toast.achievement)) {
      ImGui::Image(icon->Ref(), ImVec2(metrics.icon_size, metrics.icon_size));
      ImGui::SameLine();
    }
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, faded(style.title));
    ImGui::TextUnformatted(Tr("Achievement Unlocked"));
    ImGui::PopStyleColor();
    ImGui::TextUnformatted(Tr(toast.achievement.label).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled(" (%dG)", static_cast<int>(toast.achievement.gamerscore));
    ImGui::EndGroup();
  }
  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  return true;
}

}  // namespace ssf2t
