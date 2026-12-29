#include "window_host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <rex/kernel/export.h>
#include <rex/kernel/xboxkrnl.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/ui_system.h>

#include "aspect_ratio.h"
#include "character/ultra_fighters.h"
#include "character/ultra_move_memory.h"
#include "cursor_input.h"
#include "fight_area_state.h"
#include "input_activity.h"
#include "netplay_runtime.h"
#include "overlay_rules.h"
#include "settings.h"
#include "window_title.h"

namespace {

constexpr double kSampleSeconds = 1.0;

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_active{false};
std::atomic<rex::ui::IUISystem*> g_ui{nullptr};
// UI thread only.
rex::hid::IInputSystem* g_input = nullptr;
std::vector<Hotkey> g_hotkeys;
ssf2t::CursorHider g_cursor;
rex::PointerMode g_pointer_mode = rex::PointerMode::kFree;
bool g_input_blocked = false;

std::mutex g_filter_mutex;
std::unordered_map<uint64_t, ssf2t::ControllerActivityFilter> g_controller_filters;
std::optional<double> g_title_fps;
std::string g_shown_title;

std::mutex g_sample_mutex;
std::optional<Clock::time_point> g_sample_start;
uint64_t g_sample_frames = 0;
uint64_t g_total_frames = 0;
GuestFrameStats g_stats;

std::optional<std::string> ShownRenderResolution() {
  if (!ssf2t::Settings().show_render_resolution.Get()) {
    return std::nullopt;
  }
  const int scale = std::max(1, int(ssf2t::Settings().resolution_scale.Get()));
  return ssf2t::RenderResolutionText(scale, ssf2t::ParseAspectRatio(ssf2t::Settings().aspect_ratio.Get()));
}

// Composes all title parts together, so one update never drops another.
void RefreshTitle() {
  const std::optional<double> fps = ssf2t::Settings().show_fps.Get() ? g_title_fps : std::nullopt;
  std::string title = ssf2t::WindowTitleText(ShownRenderResolution(), fps);
  rex::ui::IUISystem* ui = g_ui.load();
  if (ui && title != g_shown_title) {
    g_shown_title = title;
    (void)ui->GetSettings().title.Set(rex::SettingLayer::kRuntime, title);
  }
}

void ShowFps(double fps) {
  if (g_active.load(std::memory_order_relaxed)) {
    const DrawableSize output = CurrentDrawableSize(*g_ui.load());
    ssf2t::g_fight_area_state.SetOutput(output.width, output.height);
    g_title_fps = fps;
    RefreshTitle();
  }
}

void CountGuestFrame() {
  if (!g_active.load(std::memory_order_relaxed)) {
    return;
  }
  std::lock_guard lock(g_sample_mutex);
  const auto now = Clock::now();
  if (!g_sample_start) {
    g_sample_start = now;
    return;
  }
  ++g_sample_frames;
  ++g_total_frames;
  const double elapsed = std::chrono::duration<double>(now - *g_sample_start).count();
  if (elapsed < kSampleSeconds) {
    return;
  }
  const double fps = g_sample_frames / elapsed;
  g_stats = {fps, elapsed * 1000.0 / g_sample_frames, g_total_frames};
  g_sample_start = now;
  g_sample_frames = 0;
  if (rex::ui::IUISystem* ui = g_ui.load()) {
    ui->PostTask([fps] { ShowFps(fps); });
  }
}

bool UiWantsMouse() {
  rex::ui::IUISystem* ui = g_ui.load();
  return ui && ui->GetImGuiIO().WantCaptureMouse;
}

void SetInputBlocked(bool blocked) {
  if (!g_input || blocked == g_input_blocked) {
    return;
  }
  g_input_blocked = blocked;
  blocked ? g_input->AcquireUIBlock() : g_input->ReleaseUIBlock();
}

void SetPointer(rex::PointerMode mode) {
  if (g_input && mode != g_pointer_mode) {
    g_pointer_mode = mode;
    g_input->SetPointerMode(mode);
  }
}

void UpdateCursor() {
  if (!g_active.load(std::memory_order_relaxed)) {
    return;
  }
  const bool ui_wants_mouse = UiWantsMouse();
  SetPointer(g_cursor.visible() || ui_wants_mouse ? rex::PointerMode::kFree : rex::PointerMode::kHidden);
  SetInputBlocked(!ssf2t::GameInputActive(g_cursor.overlay_open(), true, ui_wants_mouse));
}

void OnControllerActivity(rex::hid::PadDeviceID device, bool synthetic, const rex::hid::PadState& state) {
  if (synthetic || !g_active.load(std::memory_order_relaxed)) {
    return;
  }
  {
    std::lock_guard lock(g_filter_mutex);
    if (!g_controller_filters[device.value].Update(state)) {
      return;
    }
  }
  if (rex::ui::IUISystem* ui = g_ui.load()) {
    ui->PostTask([] {
      if (g_active.load(std::memory_order_relaxed)) {
        g_cursor.ControllerActivity();
        UpdateCursor();
      }
    });
  }
}

void ToggleFullscreen() {
  rex::ui::IUISystem* ui = g_ui.load();
  // ReXGlue's fullscreen is borderless unless ui.fullscreen_exclusive is set.
  const bool fullscreen = !ui->IsFullscreen();
  (void)ui->GetSettings().fullscreen.Set(rex::SettingLayer::kRuntime, fullscreen);
  REXLOG_INFO("Window mode: {}", fullscreen ? "borderless fullscreen" : "windowed");
  UpdateCursor();
}

class WindowHost final : public rex::ui::IUIEventListener {
 public:
  void OnUIEvent(const rex::ui::UIEvent& event) override {
    if (event.GetType() == rex::ui::UIEvent::Type::kFocus) {
      g_cursor.SetFocused(g_ui.load()->IsFocused());
      UpdateCursor();
    }
  }

  void OnInputEvent(rex::InputEvent& event) override {
    using Type = rex::InputEvent::Type;
    switch (event.type) {
      case Type::kMotion:
      case Type::kButtonDown:
      case Type::kWheel:
        if (!g_cursor.overlay_open() && !UiWantsMouse()) {
          g_cursor.MouseActivity();
        }
        UpdateCursor();
        break;
      case Type::kKeyDown:
        if (IsHotkey(event.key)) {
          event.handled = true;
        } else if (!event.repeat && !g_cursor.overlay_open()) {
          g_cursor.KeyboardActivity();
          UpdateCursor();
        }
        break;
      default:
        break;
    }
  }

 private:
  // The keys HotkeyWatcher reads, which must not reach the game as well.
  static bool IsHotkey(rex::VirtualKey key) {
    return key == rex::VirtualKey::kF2 || key == rex::VirtualKey::kF3 || key == rex::VirtualKey::kF7 ||
           key == rex::VirtualKey::kF11;
  }
};

// Reads the keys from ImGui, which sees them also while an overlay holds the keyboard and window listeners get none.
class HotkeyWatcher final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO&) override {
    if (g_active.load(std::memory_order_relaxed)) {
      if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) {
        ToggleFullscreen();
      }
      for (const Hotkey& hotkey : g_hotkeys) {
        if (ImGui::IsKeyPressed(hotkey.key, false)) {
          hotkey.press();
        }
      }
    }
    UpdateCursor();
    return true;
  }
};

WindowHost window_host;
HotkeyWatcher hotkey_watcher;
rex::ScopeGuard g_listener;
rex::ScopeGuard g_watcher;

}  // namespace

void AttachWindowHost(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input, std::vector<Hotkey> hotkeys) {
  g_ui = &ui;
  g_input = &input;
  g_hotkeys = std::move(hotkeys);
  g_cursor = ssf2t::CursorHider{};
  g_cursor.SetFocused(ui.IsFocused());
  {
    std::lock_guard lock(g_filter_mutex);
    g_controller_filters.clear();
  }
  RefreshTitle();
  g_active.store(true, std::memory_order_relaxed);
  g_listener = ui.AddEventListener(window_host);
  g_watcher = ui.AddDialog(hotkey_watcher);
  rex::hid::SetInputActivityCallback(OnControllerActivity);
  UpdateCursor();
}

void SetCursorOverlayOpen(bool open) {
  if (!g_active.load(std::memory_order_relaxed)) {
    return;
  }
  g_cursor.SetOverlayOpen(open);
  UpdateCursor();
}

void* WindowNativeHandle(rex::ui::IUISystem& ui) {
  const auto native = ui.GetNativeWindow();
  return native ? native->window : nullptr;
}

float WindowContentScale(rex::ui::IUISystem& ui) {
  const float scale = ui.GetContentScale();
  return scale > 0.0f ? scale : 1.0f;
}

DrawableSize CurrentDrawableSize(rex::ui::IUISystem& ui) {
#if defined(_WIN32)
  if (const HWND handle = static_cast<HWND>(WindowNativeHandle(ui)); handle != nullptr) {
    RECT rect{};
    if (GetClientRect(handle, &rect)) {
      const int width = rect.right - rect.left;
      const int height = rect.bottom - rect.top;
      if (width > 0 && height > 0) {
        return {width, height};
      }
    }
  }
#endif
  if (!ui.HasWindow()) {
    return {};
  }
  const ImVec2 size = ui.GetImGuiIO().DisplaySize;
  const float scale = WindowContentScale(ui);
  return {int(size.x * scale + 0.5f), int(size.y * scale + 0.5f)};
}

void DetachWindowHost() {
  if (!g_ui.load()) {
    return;
  }
  rex::hid::SetInputActivityCallback(nullptr);
  g_watcher = {};
  g_listener = {};
  SetPointer(rex::PointerMode::kFree);
  SetInputBlocked(false);
  g_active.store(false, std::memory_order_relaxed);
  g_hotkeys.clear();
  g_input = nullptr;
  g_ui = nullptr;
}

GuestFrameStats GetGuestFrameStats() {
  std::lock_guard lock(g_sample_mutex);
  return g_stats;
}

namespace {

// The SDK's VdSwap. On Linux the hook below, named like it, also takes its place in the SDK's export table, so the
// original is the next definition after the program's own.
PPCFunc* OriginalSwap() {
  PPCFunc* original = nullptr;
#if defined(_WIN32)
  for (const rex::kernel::ExportEntry& entry : rex::kernel::GetExports(rex::kernel::ExportModule::kXboxkrnl)) {
    if (entry.name == "VdSwap") {
      original = entry.fn;
    }
  }
#else
  original = reinterpret_cast<PPCFunc*>(dlsym(RTLD_NEXT, "__imp__VdSwap"));
#endif
  if (!original) {
    REXLOG_ERROR("ReXGlue's VdSwap was not found; the game cannot show frames");
  }
  return original;
}

}  // namespace

REX_HOOK_RAW(__imp__VdSwap) {
  static PPCFunc* const original = OriginalSwap();
  if (original) {
    original(ctx, base);
  }
  CountGuestFrame();
  if (ssf2t::character::UltraFightersEnabled()) ssf2t::character::ReserveUltraMoveMemory();
  ssf2t::PumpNetplayNetwork(base);
}
