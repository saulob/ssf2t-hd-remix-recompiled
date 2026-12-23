#include "ping_display.h"

#include <memory>
#include <string>

#include <rex/ui/ui_system.h>

#include "corner_overlay.h"
#include "frame_counter.h"
#include "online_runtime.h"
#include "port_settings.h"

namespace ssf2t {
namespace {

class PingOverlay final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO&) override {
    if (!PingVisible(Settings().online_enabled.Get(), Settings().online_ping_display.Get())) return true;
    const auto [link, rtt] = Online().netplay_info();
    const bool counter = FrameCounterVisible(Settings().show_frame_counter.Get(), GetGuestFrameStats());
    DrawCornerText(PingText(MeasuredRtt(link, rtt)), PingSlot(counter));
    return true;
  }
};

}  // namespace

void CreatePingDisplay(rex::ui::IUISystem& ui) { ui.AddDialog(std::make_unique<PingOverlay>()); }

void TogglePingDisplay() {
  if (!Settings().online_enabled.Get()) return;
  (void)Settings().online_ping_display.Set(rex::SettingLayer::kRuntime, !Settings().online_ping_display.Get());
}

}  // namespace ssf2t
