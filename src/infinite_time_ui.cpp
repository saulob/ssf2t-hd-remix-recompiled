#include "infinite_time_ui.h"

#include <cfloat>
#include <chrono>
#include <memory>

#include <imgui.h>

#include <rex/ui/ui_system.h>

#include "frame_counter.h"
#include "infinite_time.h"
#include "localization/ui_text.h"
#include "port_settings.h"
#include "window_host.h"

namespace ssf2t {
namespace {

constexpr ImU32 kPanelColor = IM_COL32(12, 10, 8, 190);
constexpr ImU32 kBorderColor = IM_COL32(255, 133, 20, 255);
constexpr ImU32 kTextColor = IM_COL32(255, 255, 255, 255);

InfiniteTimeNotice g_notice;

double NowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

class InfiniteTimeNoticeOverlay final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    const bool frame_counter_shown = Settings().show_frame_counter.Get();
    const bool frame_counter_visible = FrameCounterVisible(frame_counter_shown, GetGuestFrameStats());
    if (!g_notice.Visible(NowSeconds(), StartupNoticeReady(frame_counter_shown, frame_counter_visible))) {
      return true;
    }
    const char* text = Tr(g_notice.text());
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    const ImVec2 text_size = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    const ImVec2 pad(size * 0.6f, size * 0.3f);
    const float top = size * 3.0f;
    const ImVec2 p1(io.DisplaySize.x - size, top + text_size.y + pad.y * 2);
    const ImVec2 p0(p1.x - text_size.x - pad.x * 2, top);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(p0, p1, kPanelColor, size * 0.5f);
    draw->AddRect(p0, p1, kBorderColor, size * 0.5f, 0, 1.0f);
    draw->AddText(font, size, ImVec2(p0.x + pad.x, p0.y + pad.y), kTextColor, text);
    return true;
  }
};

}  // namespace

void CreateInfiniteTimeNotice(rex::ui::IUISystem& ui) {
  ui.AddDialog(std::make_unique<InfiniteTimeNoticeOverlay>());
}

void ShowInfiniteTimeNotice(bool enabled, double seconds) {
  g_notice.Show(enabled, seconds, NowSeconds());
}

void ShowInfiniteTimeMessage(const char* text, double seconds) {
  g_notice.ShowText(text, seconds, NowSeconds());
}

void QueueStartupInfiniteTimeNotice(bool enabled) {
  g_notice.QueueStartup(enabled, kInfiniteTimeStartupNoticeSeconds);
}

}  // namespace ssf2t
