#include "invite_ui.h"

#include <algorithm>
#include <cfloat>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rex/ui/ui_system.h>

#include "launcher.h"
#include "localization/ui_text.h"
#include "modal_dialog.h"
#include "online/friend_view.h"
#include "online_notice.h"
#include "online_runtime.h"
#include "player_match_invite.h"

namespace ssf2t {
namespace {

constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_AlwaysAutoResize;
constexpr double kInviteCheckSeconds = 0.5;
constexpr ImU32 kNoticePanel = IM_COL32(12, 10, 8, 190);
constexpr ImU32 kNoticeBorder = IM_COL32(255, 133, 20, 255);

rex::ui::IUISystem* g_ui = nullptr;
std::set<std::string> g_prompted;  // UI thread only
InputSource g_accepted_by = InputSource::kController;  // of the last invite the game has not been given; UI thread only

bool BeginCenteredWindow(const char* id, const ImGuiIO& io, bool* focused) {
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                          ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(io.DisplaySize.x * 0.3f, 0.0f), ImVec2(io.DisplaySize.x * 0.6f, FLT_MAX));
  ImGui::SetNextWindowBgAlpha(0.94f);
  if (!*focused) {
    *focused = true;
    ImGui::SetNextWindowFocus();
  }
  return ImGui::Begin(id, nullptr, kWindowFlags);
}

// The key that activates a button is still down on the frame it does; a mouse click is a release.
InputSource ActivationSource() {
  if (ImGui::IsKeyDown(ImGuiKey_GamepadFaceDown)) return InputSource::kController;
  if (ImGui::IsKeyDown(ImGuiKey_Enter) || ImGui::IsKeyDown(ImGuiKey_KeypadEnter) || ImGui::IsKeyDown(ImGuiKey_Space)) {
    return InputSource::kKeyboard;
  }
  return InputSource::kMouse;
}

}  // namespace

// Below the Infinite Time notice.
void DrawOnlineNotice(const std::string& text, const ImGuiIO& io) {
  ImGui::PushFont(LauncherRegularFont());
  const float size = ImGui::GetFontSize();
  const float wrap = io.DisplaySize.x * 0.4f;
  const ImVec2 pad(size * 0.6f, size * 0.3f);
  const ImVec2 text_size = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, wrap, text.c_str());
  const ImVec2 p0(io.DisplaySize.x - size - text_size.x - pad.x * 2, size * 5.5f);
  const ImVec2 p1(io.DisplaySize.x - size, p0.y + text_size.y + pad.y * 2);
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  draw->AddRectFilled(p0, p1, kNoticePanel, size * 0.5f);
  draw->AddRect(p0, p1, kNoticeBorder, size * 0.5f, 0, 1.0f);
  draw->AddText(ImGui::GetFont(), size, ImVec2(p0.x + pad.x, p0.y + pad.y), IM_COL32_WHITE, text.c_str(), nullptr, wrap);
  ImGui::PopFont();
}

namespace {

void Hint(const char* text) {
  ImGui::Spacing();
  ImGui::TextDisabled("%s", text);
}

class InvitePicker final : public ModalDialog {
 public:
  explicit InvitePicker(rex::ui::IUISystem& ui) : ModalDialog(ui) {}

 protected:
  void DrawContent(ImGuiIO& io) override {
    ImGui::PushFont(LauncherRegularFont());
    if (BeginCenteredWindow((std::string(Tr("Invite a friend")) + "##invite_picker").c_str(), io, &focused_)) {
      ImGui::TextUnformatted(Tr("Invite a friend"));
      ImGui::Separator();
      const std::vector<online::InviteChoice> choices = online::InviteChoices(Online().snapshot().friends);
      if (choices.empty()) ImGui::TextWrapped("%s", Tr("No friends yet. Add them on the launcher's Online page."));
      for (const online::InviteChoice& choice : choices) {
        ImGui::PushID(choice.player.c_str());
        const std::string row = choice.name + "    " + choice.status;
        const ImGuiSelectableFlags flags = choice.selectable ? 0 : ImGuiSelectableFlags_Disabled;
        if (ImGui::Selectable(row.c_str(), false, flags) && choice.selectable) {
          Online().SendInvite(choice.player);
          RequestClose();
        }
        ImGui::PopID();
      }
      Hint(Tr("A  Invite     B  Back"));
    }
    ImGui::End();
    ImGui::PopFont();
  }

 private:
  bool focused_ = false;
};

class InvitePrompt final : public ModalDialog {
 public:
  InvitePrompt(rex::ui::IUISystem& ui, online::Invite invite) : ModalDialog(ui), invite_(std::move(invite)) {}

 protected:
  void DrawContent(ImGuiIO& io) override {
    if (!StillOpen()) {
      g_prompted.erase(invite_.id);  // one the service gives back after a reconnection is offered again
      RequestClose();
      return;
    }
    ImGui::PushFont(LauncherRegularFont());
    if (BeginCenteredWindow((std::string(Tr("Online Match invite")) + "##invite_prompt").c_str(), io, &focused_)) {
      ImGui::PushTextWrapPos(io.DisplaySize.x * 0.55f);
      ImGui::TextUnformatted((invite_.ad.name + Tr(" invited you to an Online Match.")).c_str());
      ImGui::PopTextWrapPos();
      ImGui::Spacing();
      if (ImGui::Button(Tr("Accept"))) {
        const InputSource source = ActivationSource();
        g_accepted_by = source;
        g_prompted.erase(invite_.id);  // an invite that could not be accepted yet is offered again
        if (const auto ad = Online().AcceptInvite(invite_.id)) DeliverAcceptedInvite(*ad, source);
        RequestClose();
      }
      ImGui::SameLine();
      if (ImGui::Button(Tr("Decline"))) {
        Online().DeclineInvite(invite_.id);
        RequestClose();
      }
      Hint(Tr("A  Choose     B  Later"));
    }
    ImGui::End();
    ImGui::PopFont();
  }

 private:
  bool StillOpen() const {
    const std::vector<online::Invite> open = Online().Invites();
    return std::any_of(open.begin(), open.end(), [&](const online::Invite& invite) { return invite.id == invite_.id; });
  }

  online::Invite invite_;
  bool focused_ = false;
};

// Opens the prompt once per invite, whenever no other dialog is up, and shows what the service has to say.
class InviteWatcher final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    if (const auto ad = Online().TakeReservedInvite()) DeliverAcceptedInvite(*ad, g_accepted_by);
    CheckInvites();
    notice_.Add(Online().TakeNotices());
    if (const std::string& text = notice_.Text(ImGui::GetTime()); !text.empty()) DrawOnlineNotice(text, io);
    return true;
  }

 private:
  void CheckInvites() {
    const double now = ImGui::GetTime();
    if (now < next_check_) return;
    next_check_ = now + kInviteCheckSeconds;
    if (ModalDialog::AnyOpen()) return;
    for (online::Invite& invite : Online().Invites()) {
      if (g_prompted.count(invite.id)) continue;
      g_ui->PostTask([invite = std::move(invite)]() mutable {
        if (ModalDialog::AnyOpen() || !g_prompted.insert(invite.id).second) return;
        g_ui->AddDialog(std::make_unique<InvitePrompt>(*g_ui, std::move(invite)));
      });
      return;
    }
  }

  double next_check_ = 0;
  OnlineNotice notice_;
};

}  // namespace

void CreateInviteUi(rex::ui::IUISystem& ui) {
  g_ui = &ui;
  ui.AddDialog(std::make_unique<InviteWatcher>());
  SetInvitePickerOpener([] {
    g_ui->PostTask([] {
      if (!ModalDialog::AnyOpen()) g_ui->AddDialog(std::make_unique<InvitePicker>(*g_ui));
    });
  });
}

}  // namespace ssf2t
